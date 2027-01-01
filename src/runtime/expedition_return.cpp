#include "house_panel.h"
#include "autohouse/return_facts.h"
#include <algorithm>
#include <map>
#include <set>

namespace autohouse::panel {
using std::string;

namespace {
// A stored delta is display-only. Reject malformed history without losing
// the rest of the batch or comparing a future observation after rollback.
bool valid_change(const Json& event,long long day) try {
    const auto& start=event.at("from_day");
    const auto& end=event.at("day");
    const auto& changes=event.at("changes");
    if(!start.is_number_integer()||!end.is_number_integer()||start<0||start>end||end>day||
       !changes.is_array()||changes.empty()||changes.size()>16)return false;
    std::set<int> seen;
    for(const auto& row:changes){
        const auto& i=row.at("native_index");
        if(!i.is_number_integer()||i<0||i>=16||!seen.insert(i.get<int>()).second||
           !row.at("name").is_string()||row.at("from")==row.at("to"))return false;
        for(auto field:{"from","to"}){
            const auto& n=row.at(field);
            if(!n.is_number_integer()||n<0||n>INT32_MAX)return false;
        }
    }
    return true;
}catch(const Json::exception&){return false;}

void observe_injuries(Json& member,const Json& cat,long long day){
    if(!member.contains("room_id"))return;
    // Older receipts can carry a boolean without the sixteen counters.
    if(!cat.contains("injury_counts")&&!member.contains("last_housed_health"))return;
    if(!confirmed_injuries(cat)){
        member.erase("injured");
        member.erase("injuries");
        member["health_unconfirmed"]=true;
        return;
    }
    const auto& counts=cat.at("injury_counts");
    const auto last=member.find("last_housed_health");
    const bool known=last!=member.end()&&last->is_object()&&last->contains("counts")&&
        valid_injury_counts(last->at("counts"))&&last->contains("day")&&last->at("day").is_number_integer()&&
        last->at("day")>=0&&last->at("day")<=day;
    Json names=Json::object(),changes=Json::array();
    if(known&&last->contains("names")&&last->at("names").is_object()){
        for(size_t i=0;i<16;++i){
            const auto key=std::to_string(i);
            const auto name=last->at("names").value(key,Json(nullptr));
            if(name.is_string()&&name!="")names[key]=name;
        }
    }
    if(member.contains("injuries"))for(const auto& row:member.at("injuries")){
        const auto key=row.at("native_index").dump();
        if(row.at("name")!="伤势 #"+key)names[key]=row.at("name");
    }
    member.erase("injuries");
    for(size_t i=0;i<counts.size();++i){
        const auto key=std::to_string(i);
        const auto name=names.value(key,"伤势 #"+key);
        if(counts[i]>0)member["injuries"].push_back({{"native_index",i},{"name",name},{"count",counts[i]}});
        if(known&&last->at("counts")[i]!=counts[i])
            changes.push_back({{"native_index",i},{"name",name},{"from",last->at("counts")[i]},{"to",counts[i]}});
    }
    if(!changes.empty())member["last_injury_change"]={{"from_day",last->at("day")},{"day",day},{"changes",changes}};
    member["last_housed_health"]={{"day",day},{"counts",counts},{"names",names}};
}

// Import only identity and origin. The pending command and coordinates from
// another process must never become an executable request.
Json interrupted_batch(const Json& s,const Json& old) try {
    if(!old.is_object()||old.value("preview_only",false))return nullptr;
    const auto phase=old.at("phase").get<string>();
    if(phase!="staging"&&phase!="choosing"&&phase!="returning"&&phase!="stopped"&&
       phase!="boxing"&&phase!="recalling")return nullptr;
    const auto& journal=old.at("journal");
    const auto& report=old.at("preview");
    const auto session=old.at("session_id").get<string>();
    if(!journal.is_object()||journal.at("schema_version")!=1||journal.at("phase")=="returned"||
        session.empty()||s.at("source").at("session_id")==session||
        old.at("save_id")!=s.at("save_id")||old.at("day")!=s.at("day")||
        journal.at("game_build_id")!=s.at("game_build_id")||report.at("game_build_id")!=s.at("game_build_id"))return nullptr;
    for(auto k:{"save_id","session_id","day","state_version"})
        if(old.at(k)!=journal.at(k)||old.at(k)!=report.at(k))return nullptr;
    std::map<string,const Json*> pool;
    for(const auto& item:report.at("pool"))
        if(!pool.emplace(item.at("id").get<string>(),&item).second)return nullptr;
    if(pool.size()!=journal.at("members").size()||pool.size()>512)return nullptr;
    // Validate the receipt as a unit. Current presence and identity are
    // checked per cat in reconcile_interruption, including on first import.
    Json members=Json::array();
    for(const auto& member:journal.at("members")){
        const auto id=member.at("id").get<string>();
        const auto room=member.at("origin").get<string>();
        const auto& row=*pool.at(id);
        const auto native=member.at("native_id64").get<string>();
        if(row.at("origin")!=room||room=="Floor1_Small"||native.empty()||
            (row.contains("native_id64")&&row.at("native_id64")!=native))return nullptr;
        pool.erase(id);
        if(member.at("claimed")==true)
            members.push_back({{"id",id},{"native_id64",native},{"origin",room}});
    }
    return {{"session_id",session},{"state_version",old.at("state_version")},{"members",members}};
} catch(const Json::exception&){return nullptr;}
  catch(const std::out_of_range&){return nullptr;}
}

Json reconcile_interruption(const Json& s,const Json& receipt,const Json& previous) try {
    if(s.at("save_id")!="steamcampaign03.sav"||s.at("complete")!=true||s.at("house_scene_ready")!=true||
       s.at("snapshot_kind")!="live_house"||s.at("source").at("session_id").get<string>().empty())return nullptr;
    const bool bound=previous.is_object()&&previous.value("schema_version",0)==1&&
        previous.at("save_id")==s.at("save_id")&&previous.at("day")==s.at("day")&&
        previous.at("game_build_id")==s.at("game_build_id")&&previous.at("members").is_array();
    // Remember consumed receipts even after all cats are home. A later manual
    // trip outside must not revive a reminder from an already resolved batch.
    const bool consumed=bound&&receipt.is_object()&&receipt.contains("session_id")&&receipt.contains("state_version")&&
        previous.at("session_id")==receipt.at("session_id")&&previous.at("state_version")==receipt.at("state_version");
    const auto incoming=consumed?Json(nullptr):interrupted_batch(s,receipt);
    if(!bound&&!incoming.is_object())return nullptr;
    const auto& source=incoming.is_object()?incoming:previous;
    std::map<string,const Json*> cats;
    for(const auto& c:s.at("cats"))if(!cats.emplace(c.at("id").get<string>(),&c).second)return nullptr;
    std::set<string> rooms,seen;
    for(const auto& room:s.at("rooms"))rooms.insert(room.at("id").get<string>());
    Json members=Json::array();
    const auto append=[&](const Json& entries){
        for(const auto& entry:entries){
            const auto id=entry.at("id").get<string>();
            const auto room=entry.at("origin").get<string>();
            if(!cats.contains(id)||!rooms.contains(room)||room=="Floor1_Small")continue;
            const auto& c=*cats.at(id);
            if(entry.at("native_id64").get<string>().empty()||!c.contains("native_id64")||c.at("native_id64")!=entry.at("native_id64")||
               c.at("alive")!=true||c.at("stray")!=false||c.at("native_resident_history")!=true||
               c.at("in_adventure_box")!=false||!c.at("room_id").is_null()||c.at("location_kind")!="outside_or_unassigned")continue;
            if(seen.insert(id).second)
                members.push_back({{"id",id},{"origin",room},{"native_id64",entry.at("native_id64")},{"name",c.value("name","")}});
        }
    };
    if(incoming.is_object())append(incoming.at("members"));
    if(bound)append(previous.at("members"));
    return {{"schema_version",1},{"save_id",s.at("save_id")},{"day",s.at("day")},{"game_build_id",s.at("game_build_id")},
        {"session_id",source.at("session_id")},{"state_version",source.at("state_version")},{"members",members}};
} catch(const Json::exception&){return nullptr;}

// A completed pool receipt proves the player's selection, never a departure.
// Keep no coordinates, commands or game pointers in the follow-up record.
Json selected_members(const Json& receipt) try {
    if(!receipt.is_object()||receipt.at("phase")!="returned"||receipt.at("save_id")!="steamcampaign03.sav"||
       !receipt.at("pending").is_null()||receipt.value("preview_only",false))return nullptr;
    const auto& journal=receipt.at("journal");
    const auto& report=receipt.at("preview");
    const auto& seen=receipt.at("observed");
    if(journal.at("phase")!="returned"||journal.at("schema_version")!=1||
       journal.at("game_build_id")!=report.at("game_build_id")||!seen.at("blocked").empty()||
       !seen.at("outside").empty()||!seen.at("selected").is_array()||seen.at("selected").empty())return nullptr;
    for(const auto* k:{"save_id","session_id","day","state_version"})
        if(receipt.at(k)!=journal.at(k)||receipt.at(k)!=report.at(k))return nullptr;
    auto ids=seen.at("selected").get<std::set<string>>();
    if(ids.size()!=seen.at("selected").size()||ids.size()>512)return nullptr;
    Json list=Json::array();
    for(const auto& member:journal.at("members")){
        const auto id=member.at("id").get<string>();
        if(!ids.contains(id))continue;
        if(member.at("claimed")!=true||member.value("return_requested",false)||
           member.at("native_id64").get<string>().empty()||member.at("origin")=="Floor1_Small")return nullptr;
        const auto& pool=report.at("pool");
        const auto row=std::find_if(pool.begin(),pool.end(),[&](const Json& c){return c.at("id")==id;});
        if(row==pool.end()||row->at("origin")!=member.at("origin")||
            (row->contains("native_id64")&&row->at("native_id64")!=member.at("native_id64")))return nullptr;
        ids.erase(id);
        list.push_back({{"id",id},{"native_id64",member.at("native_id64")},{"origin",member.at("origin")}});
        if(member.contains("before_staging")){
            const auto& before=member.at("before_staging");
            if(before.contains("facts")&&before.at("facts").is_object())list.back()["before_staging"]["facts"]=before.at("facts");
            for(const auto* field:{"injured","retired","breeding_eligible","expedition_eligible","class_id","level"})
                if(before.contains(field))list.back()["before_staging"][field]=before.at(field);
        }
    }
    if(!ids.empty())return nullptr;
    return {{"schema_version",1},{"save_id",journal.at("save_id")},{"game_build_id",journal.at("game_build_id")},
        {"day",journal.at("day")},{"session_id",journal.at("session_id")},{"state_version",journal.at("state_version")},
        {"members",list}};
} catch(const Json::exception&){return nullptr;}

// Keep earlier unresolved observations separate from the latest receipt.
// They are never members of the new controller journal or its return actions.
Json merge_selection(const Json& previous,Json chosen,bool recovering) try {
    if(!previous.is_object()||previous.at("schema_version")!=1||
       previous.at("game_build_id")!=chosen.at("game_build_id")||
       previous.at("save_id")!=chosen.at("save_id"))return chosen;
    if(previous.at("session_id")==chosen.at("session_id")&&
       previous.at("state_version")==chosen.at("state_version")&&
       previous.at("day")==chosen.at("day"))return previous;
    // An old receipt found at startup must not replace a more recent observation.
    // A new in-game selection after a save rollback starts its own timeline.
    if(previous.at("day")>chosen.at("day")||previous.value("observed_day",0LL)>chosen.at("day")||
       (previous.at("session_id")==chosen.at("session_id")&&previous.at("state_version")>chosen.at("state_version")))
        return recovering?previous:chosen;
    std::set<string> ids;
    for(const auto& member:chosen.at("members"))ids.insert(member.at("id").get<string>());
    Json earlier=Json::array();
    for(const auto* key:{"members","earlier"}){
        if(!previous.contains(key))continue;
        for(const auto& member:previous.at(key)){
            const auto state=member.value("status","");
            if(state=="home"||state=="other_room"||state=="dead"||state=="dead_removed")continue;
            const auto id=member.at("id").get<string>();
            if(!ids.insert(id).second||earlier.size()>=512)continue;
            Json row={{"id",id},{"native_id64",member.at("native_id64")},{"origin",member.at("origin")},
                      {"selected_day",member.value("selected_day",previous.at("day"))}};
            for(const auto* field:{"last_missing_day","before_staging","first_housed","last_housed_health","last_injury_change"})
                if(member.contains(field))row[field]=member.at(field);
            earlier.push_back(std::move(row));
        }
    }
    if(!earlier.empty())chosen["earlier"]=std::move(earlier);
    return chosen;
} catch(const Json::exception&){return chosen;}

Json follow_selection(const Json& house,const Json& selection) try {
    if(!selection.is_object()||selection.at("schema_version")!=1||house.at("complete")!=true||
       house.at("snapshot_kind")!="live_house"||house.at("house_scene_ready")!=true||
       house.at("save_id")!="steamcampaign03.sav"||house.at("save_id")!=selection.at("save_id")||
       house.at("game_build_id")!=selection.at("game_build_id")||!selection.at("members").is_array()||
       selection.at("members").empty()||selection.at("members").size()>512)return nullptr;
    const auto day=house.at("day").get<long long>();
    if(day<selection.at("day").get<long long>()||day<selection.value("observed_day",0LL))return nullptr;
    std::map<string,const Json*> cats;
    for(const auto& cat:house.at("cats"))if(!cats.emplace(cat.at("id").get<string>(),&cat).second)return nullptr;
    std::set<string> rooms,seen;
    for(const auto& room:house.at("rooms"))rooms.insert(room.at("id").get<string>());
    auto result=selection;
    result["observed_day"]=day;
    const auto observe=[&](Json& members,bool earlier){
        for(auto& member:members){
            if(earlier&&(!member.at("selected_day").is_number_integer()||member.at("selected_day")>selection.at("day")))return false;
            const auto id=member.at("id").get<string>(),origin=member.at("origin").get<string>();
            if(!seen.insert(id).second||member.at("native_id64").get<string>().empty()||
               !rooms.contains(origin)||origin=="Floor1_Small")return false;
            member["status"]="unknown";
            member.erase("health_unconfirmed");
            if(member.contains("last_injury_change")&&!valid_change(member.at("last_injury_change"),day))
                member.erase("last_injury_change");
            member.erase("current_facts");
            member.erase("since_first_housed");
            member.erase("entry_changes");
            for(const auto* field:{"name","room_id","injured","injuries","retired","breeding_eligible","expedition_eligible","class_id","level"})
                member.erase(field);
            if(!cats.contains(id)){
                if(member.contains("confirmed_dead_day")){
                    member["status"]="dead_removed";
                    continue;
                }
                member["status"]="not_observed";
                member.erase("returned_day");
                member["last_missing_day"]=day;
                continue;
            }
            const auto& c=*cats.at(id);
            if(c.at("native_id64")!=member.at("native_id64")){
                member["status"]="identity_mismatch";continue;
            }
            member["name"]=c.value("name","");
            if(c.at("alive")==false){
                member["status"]="dead";
                if(!member.contains("confirmed_dead_day"))member["confirmed_dead_day"]=day;
                continue;
            }
            if(c.at("alive")!=true||c.at("stray")!=false||c.at("native_resident_history")!=true)continue;
            member.erase("confirmed_dead_day");
            const auto& room=c.at("room_id");
            if(c.at("in_adventure_box")==true&&room=="AdventureBox")member["status"]="boxed";
            else if(c.at("in_adventure_box")==false){
                if(room.is_string()&&rooms.contains(room.get<string>())&&c.at("location_kind")=="room"){
                    member["status"]=room==origin?"home":"other_room";
                    member["room_id"]=room;
                    if(member.contains("last_missing_day")){
                        if(!member.contains("returned_day"))member["returned_day"]=day;
                        member.erase("last_missing_day");
                    }
                }else if(room.is_null()&&c.at("location_kind")=="outside_or_unassigned")member["status"]="outside";
                else if(room=="HousePipe"&&c.at("location_kind")=="pending_delivery")member["status"]="pending_delivery";
            }
            for(const auto* field:{"injured","retired","breeding_eligible","expedition_eligible"})
                if(c.contains(field)&&c.at(field).is_boolean())member[field]=c.at(field);
            if(c.contains("lifecycle")&&c.at("lifecycle").is_object()){
                const auto& life=c.at("lifecycle");
                for(const auto* field:{"class_id","level"})if(life.contains(field))member[field]=life.at(field);
            }
            if(member.value("injured",false)&&c.contains("injuries")&&c.at("injuries").is_array()){
                for(const auto& injury:c.at("injuries")){
                    if(!injury.is_object()||!injury.contains("native_index")||!injury.contains("count")||
                       !injury.at("native_index").is_number_integer()||!injury.at("count").is_number_integer()||
                       injury.at("native_index")<0||injury.at("native_index")>=16||
                       injury.at("count")<=0||injury.at("count")>INT32_MAX)continue;
                    string name;
                    if(injury.contains("metadata")&&injury.at("metadata").is_object()){
                        const auto& meta=injury.at("metadata");
                        if(meta.contains("name")&&meta.at("name").is_object()){
                            const auto zh=meta.at("name").value("zh-cn",Json(nullptr));
                            if(zh.is_string())name=zh.get<string>();
                        }
                    }
                    if(name.empty())name="伤势 #"+injury.at("native_index").dump();
                    member["injuries"].push_back({{"name",name},{"count",injury.at("count")},{"native_index",injury.at("native_index")}});
                }
            }
            observe_injuries(member,c,day);
            // An adventure can leave no complete House observation between
            // boxing and re-entry. Cancellation can look identical.
            if(member.contains("before_staging")&&!member.contains("first_housed")&&member.contains("room_id")){
                Json first={{"day",day},{"room_id",member.at("room_id")}};
                for(const auto* field:{"injured","injuries","retired","breeding_eligible","expedition_eligible","class_id","level"})
                    if(member.contains(field))first[field]=member.at(field);
                first["facts"]=return_facts(c);
                member["first_housed"]=std::move(first);
            }
            if(member.contains("room_id")){
                member["current_facts"]=return_facts(c);
                if(member.contains("first_housed")&&member.at("first_housed").contains("facts")&&
                   member.contains("before_staging")&&member.at("before_staging").contains("facts")){
                    const auto& first=member.at("first_housed").at("facts");
                    member["entry_changes"]=return_delta(member.at("before_staging").at("facts"),first);
                    member["since_first_housed"]=return_delta(first,member.at("current_facts"));
                }
            }
        }
        return true;
    };
    if(!observe(result.at("members"),false))return nullptr;
    if(result.contains("earlier")){
        auto& earlier=result.at("earlier");
        try{
            if(!earlier.is_array()||earlier.size()>512||!observe(earlier,true))result.erase("earlier");
        }catch(const Json::exception&){result.erase("earlier");}
    }
    return result;
} catch(const Json::exception&){return nullptr;}
}
