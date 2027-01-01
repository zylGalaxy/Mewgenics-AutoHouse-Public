#include "autohouse/collection.h"
#include "autohouse/diagnostics.h"
#include <fstream>
#include <map>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;
namespace fs = std::filesystem;
namespace {
using Cats = std::map<std::string,json*>;
void check(bool ok,const char* error) {
    if(!ok) throw std::runtime_error(error);
}
json load(const fs::path& path) {
    check(fs::file_size(path)<=16*1024*1024,"Collection file too large");
    std::ifstream input(path,std::ios::binary);
    return json::parse(input);
}
bool identifier(const std::string& id) {
    return !id.empty() && id.size()<=20 && id.find_first_not_of("0123456789")==std::string::npos;
}
void validate(const json& ledger,const std::string& save) {
    check(ledger.at("schema_version")==1 && ledger.at("save_id")==save &&
        ledger.at("revision").is_number_unsigned() && ledger.at("revision")<INT64_MAX &&
        ledger.at("last_day").is_number_integer() && ledger.at("last_day")>=0 &&
        ledger.at("members").is_object(),"Invalid collection ledger");
    if(ledger.contains("holds")){
        check(ledger.at("holds").is_object(),"Invalid retention records");
        for(const auto& [id,h]:ledger.at("holds").items()){
            const auto& after=h.at("after");
            check(identifier(id)&&identifier(h.at("native_id64").get<std::string>())&&h.at("name").is_string()&&
                h.at("breeding").is_boolean()&&h.at("pending").is_boolean()&&h.at("batch").is_string()&&
                (after=="decide"||after=="release"||after=="breed")&&
                (h.at("breeding")==true||h.at("pending")==true||h.at("batch")!=""),"Invalid retention");
        }
    }
    for(const auto& [id,m]:ledger.at("members").items()) {
        check(identifier(id) && identifier(m.at("native_id64").get<std::string>()) &&
            m.at("note").is_string() && m.at("name").is_string() && m.at("move_lock").is_boolean() &&
            m.at("unread").is_boolean() && m.at("last_seen").is_number_integer() &&
            m.at("last_seen")>=0 && m.at("last_seen")<=ledger.at("last_day") &&
            (m.at("death_day").is_null() ? m.at("unread")==false :
                m.at("death_day").is_number_integer() && m.at("death_day")>=0 &&
                m.at("death_day")<=m.at("last_seen")),"Invalid collection member");
    }
}
void change(json& ledger,const json& request,const json& house,const Cats& cats,std::uint64_t uptime) {
    check(request.at("save_id")==house.at("save_id") && request.at("day")==house.at("day") &&
        request.at("session_id")==house.at("source").at("session_id") &&
        request.at("revision")==ledger.at("revision") && request.at("expires").is_number_unsigned() &&
        request.at("expires")>=uptime && request.at("expires")<=uptime+15000,"Stale collection request");
    if(request.at("op")=="end_defense"){
        const auto batch=request.at("batch").get<std::string>();
        check(!batch.empty()&&request.at("confirmed")==true,"Confirm defense batch");
        auto& holds=ledger.at("holds");
        json affected=json::object();
        for(const auto& [id,h]:holds.items())if(h.at("batch")==batch)affected[id]=h.at("native_id64");
        check(!affected.empty()&&affected==request.at("affected"),"Defense batch changed");
        for(const auto& item:affected.items()){
            auto& h=holds.at(item.key());
            if(cats.contains(item.key()))check(cats.at(item.key())->at("native_id64")==item.value(),"Defense identity conflict");
            h["batch"]="";
            h["pending"]=h.at("after")=="decide";
            if(h.at("after")=="breed")h["breeding"]=true;
            if(h.at("pending")==false&&h.at("breeding")==false)holds.erase(item.key());
        }
        return;
    }
    const auto id=request.at("id").get<std::string>();
    const auto& native=request.at("native_id64");
    const auto& op=request.at("op");
    auto& members=ledger.at("members");
    const bool known=members.contains(id);
    if(known) check(members.at(id).at("native_id64")==native,"Collection identity changed");
    if(op=="read") {
        check(known && members.at(id).at("unread")==true,"No unread event");
        members.at(id)["unread"]=false;
        return;
    }
    const auto& cat=*cats.at(id);
    check(identifier(id) && identifier(native.get<std::string>()) && cat.at("native_id64")==native &&
          cat.at("alive").is_boolean(),"Unknown collection identity");
    if(known) check(members.at(id).at("death_day").is_null()==cat.at("alive").get<bool>(),
                    "Life state changed, refresh before editing");
    if(op=="retain"||op=="resume"){
        check(cat.at("alive")==true&&cat.at("stray")==false,"Only living residents can be retained");
        if(!ledger.contains("holds"))ledger["holds"]=json::object();
        auto& holds=ledger.at("holds");
        if(holds.contains(id))check(holds.at(id).at("native_id64")==native,"Retention identity conflict");
        if(op=="resume"){
            check(request.at("confirmed")==true&&holds.contains(id),"Confirm return to management");
            holds.erase(id);
            return;
        }
        const bool defend=request.at("defend").get<bool>(),breed=request.at("breeding").get<bool>();
        check(defend||breed,"Choose a retention policy");
        std::string batch;
        if(defend){
            for(const auto& entry:holds.items())if(entry.value().at("batch")!=""){
                batch=entry.value().at("batch").get<std::string>();break;
            }
            if(batch.empty())batch="defense-"+ledger.at("revision").dump();
        }
        const auto& after=request.at("after");
        check(after=="decide"||after=="release"||after=="breed","Unknown post-defense policy");
        holds[id]={{"native_id64",native},{"name",cat.at("name")},{"batch",batch},
            {"breeding",breed},{"after",after},{"pending",false}};
        return;
    }
    if(op=="remove") {
        check(known && request.at("confirmed")==true,"Confirmation required");
        members.erase(id);
        return;
    }
    check(op=="save" && request.at("note").get<std::string>().size()<=2048 &&
        request.at("move_lock").is_boolean(),"Invalid collection edit");
    if(!known) members[id]={{"native_id64",native},{"death_day",cat.at("alive")==false?house.at("day"):json(nullptr)},{"unread",false}};
    members[id]["note"]=request.at("note");
    members[id]["move_lock"]=request.at("move_lock");
}
void guard(json& cat,const char* reason,bool lock) {
    cat["disposal_blocked"]=true;
    cat["collection_guard"]=reason;
    if(lock) cat["user_protected"]=true;
}
}

void observe_collection(json& house,const fs::path& root,const fs::path& mailbox,std::uint64_t uptime) {
    if(house.value("snapshot_kind","")!="live_house" || !house.value("complete",false) ||
       !house.value("house_scene_ready",false) || !house.at("source").value("live_memory",false)) return;
    json receipt=nullptr;
    const auto processing=mailbox/"collection-processing.json";
    try {
        const auto save=house.at("save_id").get<std::string>();
        const auto day=house.at("day").get<long long>();
        check(!root.empty() && day>=0 && save.size()>=7&&save.size()<=100&&save.ends_with(".sav")&&
            save.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==save.size()-4&&
            identifier(save.substr(save.size()-6,2)) &&
            !house.at("source").at("session_id").get<std::string>().empty(),"Unknown collection scope");
        const auto directory=root/save, file=directory/"ledger.json";
        // A missing file in an initialized directory is a failure, never an empty list.
        const auto old=fs::exists(directory)?load(file):json{{"schema_version",1},{"save_id",save},
            {"revision",0u},{"last_day",0},{"members",json::object()}};
        validate(old,save);
        check(old.at("last_day")<=day,"Save predates collection observations");
        auto next=old;
        if(old.contains("campaign_identity"))
            check(house.contains("campaign_identity")&&house.at("campaign_identity")==old.at("campaign_identity"),
                  "Review changed campaign before reading collection");
        if(house.contains("campaign_identity")){
            check(house.at("campaign_identity").is_string()&&house.at("campaign_identity")!="","Invalid campaign identity");
            if(!old.contains("campaign_identity"))
                check(old.at("members").empty()&&old.value("holds",json::object()).empty(),"Rebind legacy collection first");
            next["campaign_identity"]=house.at("campaign_identity");
        }
        Cats cats;
        for(auto& c:house.at("cats"))
            check(cats.emplace(c.at("id").get<std::string>(),&c).second,"Duplicate cat ID");
        const auto pending=mailbox/"collection-request.json";
        const bool interrupted=fs::exists(processing);
        if(interrupted||fs::exists(pending)) {
            if(!interrupted)fs::rename(pending,processing);
            receipt={{"success",false},{"recovered",interrupted}};
            try {
                const auto request=load(processing);
                const auto key=request.at("request_id").get<std::string>();
                check(!key.empty()&&key.size()<=128,"Bad collection request ID");
                receipt["request_id"]=key;
                json stamp={{"id",key},{"session_id",request.at("session_id")},{"revision",request.at("revision")}};
                if(interrupted){
                    // A crash between the ledger replacement and receipt publication
                    // can only be acknowledged from the durable commit marker.
                    check(request.at("save_id")==save&&old.contains("last_edit")&&old.at("last_edit")==stamp,
                        "Interrupted edit not confirmed. Refresh the ledger before deciding.");
                }else{
                    change(next,request,house,cats,uptime);
                    next["last_edit"]=stamp;
                }
                receipt["success"]=true;
            } catch(const std::exception& e) {
                next=old;
                receipt["error"]=e.what();
            }
        }
        json status=json::object();
        unsigned unread=0;
        for(auto& [id,m]:next.at("members").items()) {
            status[id]=m.at("death_day").is_null()?"missing":"unlocated";
            if(cats.contains(id)) {
                auto& cat=*cats.at(id);
                if(cat.at("native_id64")!=m.at("native_id64") ||
                   (!m.at("death_day").is_null() && cat.at("alive")==true)) {
                    status[id]="conflict";
                    guard(cat,"collection_identity_conflict",true);
                } else {
                    guard(cat,"collection",m.at("move_lock").get<bool>());
                    if(cat.at("alive").is_boolean()) {
                        m["name"]=cat.at("name");
                        m["last_seen"]=day;
                        status[id]=cat.at("alive")==true?"alive":"dead";
                        if(cat.at("alive")==false && m.at("death_day").is_null()) {
                            m["death_day"]=day;
                            m["unread"]=true;
                            m["notification_session"]=house.at("source").at("session_id");
                        }
                    }
                }
            }
            if(m.at("unread")==true) ++unread;
        }
        if(next.contains("holds"))for(auto& [id,h]:next.at("holds").items()){
            if(!cats.contains(id))continue;
            auto& cat=*cats.at(id);
            if(cat.at("native_id64")!=h.at("native_id64")){
                guard(cat,"retention_identity_conflict",true);
                continue;
            }
            h["name"]=cat.at("name");
            if(cat.at("alive")!=true)continue;
            cat["retention"]=h;
            if(!cat.contains("collection_guard"))
                guard(cat,h.at("batch")!=""?"defense":h.at("pending")==true?"post_defense":"long_term_breeding",false);
        }
        if(!next.at("members").empty()||(next.contains("holds")&&!next.at("holds").empty()))next["last_day"]=day;
        if(next!=old) {
            next["revision"]=old.at("revision").get<std::uint64_t>()+1;
            validate(next,save);
            write_json(file,next);
        }
        next["ready"]=true;
        next["status"]=std::move(status);
        next["unread_count"]=unread;
        house["collection"]=std::move(next);
    } catch(const std::exception& e) {
        house["collection"]={{"ready",false},{"error",e.what()}};
        for(auto& cat:house.at("cats")) guard(cat,"collection_unavailable",true);
        if(!receipt.is_null()) {receipt["success"]=false;receipt["error"]=e.what();}
    }
    // Failure to publish a receipt must not undo the committed protection.
    if(!receipt.is_null()) try {
        if(house.at("collection").at("ready")==true)receipt["revision"]=house.at("collection").at("revision");
        write_json(mailbox/"collection-result.json",receipt);
        fs::remove(processing);
    } catch(const std::exception&) {}
}
}
