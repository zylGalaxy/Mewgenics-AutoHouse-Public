#include "autohouse/runtime_book.h"
#include "autohouse/all7_routes.h"
#include "autohouse/diagnostics.h"
#include <algorithm>
#include <fstream>
#include "autohouse/disposition.h"
#include <utility>

namespace autohouse {
using nlohmann::json;
namespace fs=std::filesystem;
namespace {
void ensure(bool ok,const char* error){if(!ok)throw std::runtime_error(error);}
json load_record(const fs::path& path){
    ensure(fs::file_size(path)<16*1024*1024,"Oversized house record");
    std::ifstream in(path,std::ios::binary);
    return json::parse(in);
}
json identities(const json& s){
    json ids=json::object();
    std::set<std::string> seen;
    for(const auto& c:s.at("cats")){
        const auto id=c.at("id").get<std::string>(),native=c.at("native_id64").get<std::string>();
        ensure(!id.empty()&&!native.empty()&&!ids.contains(id)&&seen.insert(native).second,"Ambiguous household identity");
        if(c.at("stray")==false)ids[id]=native;
    }
    return ids;
}
void check_scope(const json& s,const json& request){
    ensure(request.at("save_id")==s.at("save_id")&&request.at("day")==s.at("day")&&
        request.at("session_id")==s.at("source").at("session_id")&&request.at("state_version")==s.at("state_version")&&
        request.at("schema_version")==1&&request.at("request_id").is_string()&&request.at("request_id")!=""&&
        !request.contains("selection_context")&&!request.contains("planner_context")&&!request.contains("furniture_context")&&
        !request.value("save_house",false),"Stale or mixed population request");
}
}
bool RuntimeBook::ready()const{return session_&&session_->writable()&&!session_->record().value("pending",true);}
bool RuntimeBook::pending()const{return !claim_.is_null();}
void RuntimeBook::check(const fs::path& root,Edition e,json& s){
    const auto save=s.at("save_id").get<std::string>();
    ensure(s.at("complete")==true&&s.at("house_scene_ready")==true&&s.at("source").at("live_memory")==true&&
           permits(e,"population",s.at("game_build_id").get<std::string>(),save,"House",false),"Unverified save or scene");
    const auto current=identities(s);
    const auto path=root/"records"/(save+".json");
    const auto marker=root/"bindings"/(save+".json");
    if(!session_||save_!=save){
        ensure(!pending(),"Pending reduction on another save");
        cancel();session_.reset();save_=save;
        squad_seen_=false;
        const bool bound=fs::exists(marker);
        ensure(bound==fs::exists(path),"House record or binding is missing");
        const auto id=bound?load_record(marker).at("identity").get<std::string>():
            s.at("source").at("session_id").get<std::string>()+"/"+save;
        auto lease=std::make_unique<EditionSession>(root,e,save,id);
        if(!bound){
            ensure(!current.empty(),"No residents to establish identity");
            json initial={{"schema",1},{"save_id",save},{"identity",id},{"pending",false},{"day",s.at("day")},
                {"completed",0},{"planned",false},{"epoch",1},{"identities",current},{"removed",json::object()}};
            for(auto key:{"tasks","pending_returns","collection","movement_locks","manual_rooms"})initial[key]=json::array();
            lease->initialize(initial);
            write_json(marker,{{"identity",id},{"schema",1},{"save_id",save}});
        }
        session_=std::move(lease);
    }
    ensure(ready()||pending(),"Unfinished or unreadable household ledger");
    const auto& record=session_->record();
    ensure(load_record(path)==record,"House record changed outside this session");
    ensure(record.at("day")<=s.at("day"),"Restored earlier save needs reconciliation");
    const auto& old=record.at("identities");
    bool linked=false;
    for(const auto& [id,native]:current.items()){
        ensure(!record.at("removed").contains(id),"Removed identity reappeared; check rollback");
        if(!old.contains(id))continue;
        ensure(old.at(id)==native,"Reused resident identity");
        linked=true;
    }
    ensure(linked,"No common resident identity; check campaign");
    // Cancelling NPCMapDrawer may clear the native history flag even for a
    // known resident. Keep that identity in stock and preserve the raw flag.
    const auto rooms=record.value("last_rooms",json::object());
    for(auto& c:s.at("cats")){
        const auto id=c.at("id").get<std::string>();
        if(!old.contains(id))continue;
        ensure(c.at("native_id64")==old.at(id),"Reused resident identity outside");
        if(c.at("alive")!=true||!c.value("stray",false)||c.value("location_kind","")!="outside_or_unassigned")continue;
        c["stray"]=false;
        c["prior_resident_outside"]=true;
        c["disposal_blocked"]=true;
        if(s.contains("stray_cat_ids")){
            auto& ids=s.at("stray_cat_ids");
            ids.erase(std::remove(ids.begin(),ids.end(),json(id)),ids.end());
        }
        if(rooms.contains(id))s["pending_returns"].push_back({{"id",id},{"native_id64",old.at(id)},
            {"room_id",rooms.at(id)},{"reason","known_resident_outside"}});
    }
}
void RuntimeBook::observe(json& s,const DailyPlanConfig* cfg,bool planned){
    ensure(ready()||pending(),"Missing house lease");
    auto next=session_->record();
    const auto current=identities(s);
    ensure(s.at("collection").at("ready")==true,"Verify collection ledger");
    if(next.at("day")!=s.at("day")){
        ensure(!pending(),"Pending batch crossed day");
        next["day"]=s.at("day");next["completed"]=0;next["planned"]=false;cancel();
    }
    if(planned)next["planned"]=true;
    const auto tracking=s.value("runtime_task_tracking",json::object());
    if(tracking.value("in_scope",false)){
        ensure(tracking.at("ready")==true,"Task evidence missing");
        next["tasks"]=json::array();
        for(const auto& item:tracking.at("protected_ids")){
            const auto id=item.get<std::string>();
            ensure(current.contains(id)||next.at("identities").contains(id),"Unverified task identity");
            next["tasks"].push_back({{"id",id},{"native_id64",current.contains(id)?current.at(id):next.at("identities").at(id)}});
        }
    }else if(!next.at("tasks").empty()){
        // A different edition without a task adapter must not silently drop a lock.
        s["runtime_task_tracking"]={{"in_scope",true},{"ready",false},{"error","task_config_missing"},{"protected_ids",json::array()}};
        for(const auto& row:next.at("tasks"))s["runtime_task_tracking"]["protected_ids"].push_back(row.at("id"));
        s["management_ready"]=false;
    }
    if(cfg){
        const auto rooms=planner_settings(s,cfg->planner).managed_rooms();
        next["manual_rooms"]=json::array();
        for(const auto& r:s.at("rooms"))if(!rooms.contains(r.at("id").get<std::string>()))next["manual_rooms"].push_back(r.at("id"));
    }
    next["identities"].update(current);
    if(!next.contains("last_rooms"))next["last_rooms"]=json::object();
    for(const auto& c:s.at("cats"))if(c.at("alive")==true&&c.at("stray")==false&&c.value("location_kind","")=="room"&&
            !c.value("in_adventure_box",true)&&c.at("room_id").is_string())
        next["last_rooms"][c.at("id").get<std::string>()]=c.at("room_id");
    for(auto key:{"collection","movement_locks"})next[key]=json::array();
    for(const auto& [id,info]:s.at("collection").at("members").items()){
        auto member=json{{"id",id},{"native_id64",info.at("native_id64")}};
        ensure(!current.contains(id)||current.at(id)==info.at("native_id64"),"Collection identity conflict");
        next["collection"].push_back(member);
        if(info.at("move_lock")==true)next["movement_locks"].push_back(member);
    }
    json returns=json::object();
    for(const auto& item:next.at("pending_returns"))returns[item.at("id").get<std::string>()]=item;
    if(s.contains("pending_returns"))for(const auto& item:s.at("pending_returns"))returns[item.at("id").get<std::string>()]=item;
    for(const auto& c:s.at("cats")){
        const auto id=c.at("id").get<std::string>();
        if(!returns.contains(id))continue;
        ensure(c.at("native_id64")==returns.at(id).at("native_id64"),"Return identity changed");
        if((c.at("location_kind")=="room"&&c.at("in_adventure_box")==false)||c.at("alive")==false)returns.erase(id);
    }
    next["pending_returns"]=json::array();
    for(const auto& item:returns)next["pending_returns"].push_back(item);
    if(!returns.empty())s["pending_returns"]=next.at("pending_returns");
    if(!pending()&&next!=session_->record())session_->publish(next);
    const auto& r=session_->record();
    s["house_record"]={{"identity",r.at("identity")},{"day",r.at("day")},{"epoch",r.at("epoch")},
        {"completed",r.at("completed")},{"manual_rooms",r.at("manual_rooms")},{"ready",true}};
    if(cfg&&cfg->policy.squad_first){
        squad_seen_=squad_seen_||ready_squad(house_from_json(s));
        s["house_record"]["squad_seen"]=squad_seen_;
    }
}
void RuntimeBook::mark_planned(long long day){
    if(!ready()||session_->record().at("day")!=day)return;
    auto next=session_->record();
    next["planned"]=true;
    session_->publish(next);
}
json RuntimeBook::preview(const json& s,const DailyPlanConfig& cfg,const json& request){
    cancel();
    check_scope(s,request);
    ensure(ready()&&request.at("execute")==false&&request.at("actions")==json::array()&&
        request.at("population").at("confirmed_save")==s.at("save_id")&&
        request.at("population").at("confirmed_target")==cfg.husbandry.at("target")&&cfg.husbandry.at("enabled")==true,
        "Confirm the active save and population target");
    const auto report=session_->review(s,cfg,request.at("population").value("choices",json::object()));
    preview_={{"id",request.at("request_id")},{"report",report}};
    return report;
}
json RuntimeBook::claim(const json& s,const DailyPlanConfig& cfg,const json& request){
    auto previous=std::exchange(preview_,json(nullptr));
    check_scope(s,request);
    const auto& approval=request.at("population");
    ensure(ready()&&request.at("execute")==true&&approval.at("confirmed")==true&&
        previous.at("id")==approval.at("preview_id")&&request.at("actions")==previous.at("report").at("actions"),
        "A fresh matching population preview is required");
    auto confirmed=approval;
    confirmed["scope"]=previous.at("report").at("scope");
    confirmed["actions"]=request.at("actions");
    auto result=session_->claim(s,cfg,previous.at("report"),confirmed);
    claim_=result;
    result["request_id"]=request.at("request_id");
    return result;
}
void RuntimeBook::start(json s,const DailyPlanConfig& cfg,const json& request){
    ensure(!computing()&&ready(),"Household ledger unavailable");
    auto previous=std::exchange(preview_,json(nullptr));
    check_scope(s,request);
    const auto& approval=request.at("population");
    ensure(request.at("execute").is_boolean()&&approval.at("confirmed_save")==s.at("save_id")&&
        approval.at("confirmed_target")==cfg.husbandry.at("target")&&cfg.husbandry.at("enabled")==true,
        "Confirm the active save and population target");
    if(request.at("execute")==true){
        ensure(approval.at("confirmed")==true&&previous.at("id")==approval.at("preview_id")&&
            request.at("actions")==previous.at("report").at("actions"),"Fresh batch confirmation required");
    }else ensure(request.at("actions")==json::array(),"Unexpected preview actions");
    auto ledger=record();
    ensure(session_->edition_==Edition::developer,"Developer session required");
    ledger["edition"]="developer";
    // Capture only values. No observer, native address, lease or filesystem operations on worker.
    job_=std::async(std::launch::async,[s=std::move(s),cfg,ledger,request,previous=std::move(previous)]() mutable {
        auto result=EditionSession::prepare_population(s,cfg,ledger,request,previous);
        if(request.at("execute")==true){
            auto dry=result;
            dry["execute"]=false;
            const auto check=run_disposition_request(dry,s,[&]{return s;},[](const json&){
                throw std::runtime_error("Unexpected write in preflight");
            });
            ensure(check.at("success")==true&&!check.at("game_writes").get<bool>(),"Disposition preflight failed");
        }
        json value={{"request",request},{"ledger",ledger}};
        value["snapshot"]=std::move(s);
        value["result"]=std::move(result);
        return value;
    });
}
json RuntimeBook::collect(const json& current){
    auto work=job_.get();
    auto ledger=std::move(work.at("ledger"));ledger.erase("edition");
    const auto& request=work.at("request");
    check_scope(current,request);
    ensure(ready()&&ledger==record()&&same_gameplay_observation(current,work.at("snapshot")),
        "House changed during population review");
    auto result=std::move(work.at("result"));
    if(request.at("execute")==false){
        preview_={{"id",request.at("request_id")},{"report",result}};
    }else{
        session_->reserve(result);
        claim_=result;
        result["request_id"]=request.at("request_id");
    }
    return result;
}
void RuntimeBook::finish(const json& result){
    if(!pending())return;
    auto receipt=result;
    receipt["request_id"]=claim_.at("request_id");
    receipt["actions"]=claim_.at("actions");
    if(!receipt.contains("results"))receipt["results"]=json::array();
    if(receipt.value("persistence",json::object()).value("status","")!="native_guarded_request_returned")
        receipt["success"]=false;
    session_->finish(receipt);
    claim_=nullptr;
}
}
