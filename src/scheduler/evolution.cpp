#include "autohouse/evolution.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/beta_target.h"
#include "autohouse/diagnostics.h"
#include "autohouse/husbandry.h"
#include <fstream>
#include <stdexcept>

namespace autohouse {
namespace {
using nlohmann::json;
using namespace std;
using IDs=set<string>;
void need(bool ok,const char* why){if(!ok)throw runtime_error(why);}
json settings(const DailyPlanConfig& cfg){return cfg.husbandry.value("evolution",json::object());}
IDs targets(const Policy& p){
    IDs ids;
    for(size_t k=0;k<10;++k){
        ids.insert(p.valuable_parts[k].begin(),p.valuable_parts[k].end());
        for(const auto& g:p.profiles)ids.insert(g.allowed[k].begin(),g.allowed[k].end());
    }
    return ids;
}
void protect(json& c,const string& reason){
    c["evolution_hold"]=reason;
    c["disposal_blocked"]=true;
}
json physical(const json& parts){
    json row=json::object();
    for(const auto& side:parts){
        const string name=side.at("slot");
        need(!row.contains(name),"Duplicate physical slot");
        row[name]={side.at("part_id"),side.value("birth_defect",json(nullptr)),
                   side.value("native_definition_type",json(nullptr)),side.value("lookup_part_id",side.at("part_id"))};
    }
    return row;
}
}

json evolution_slots(const json& parts){
    // 27561992: D12D0 filters ten groups with 1FEC60 before shuffling.
    // Existing definitions on either side veto the entire group.
    json result={{"open",json::array()},{"unknown",json::array()},{"occupied",json::array()},
                 {"traits",json::object()},{"asymmetric",json::array()}};
    array<int,10> known{},busy{};
    array<IDs,10> sides;
    IDs seen;
    for(const auto& part:parts){
        const string name=part.at("slot");
        auto it=find(beta_physical_slots.begin(),beta_physical_slots.end(),name);
        need(it!=beta_physical_slots.end()&&seen.insert(name).second,"Unknown or repeated physical side");
        const auto k=beta_logical_slots[size_t(it-beta_physical_slots.begin())];
        const auto id=part.at("part_id").get<uint32_t>();
        sides[k].insert(to_string(id));
        const bool index=name=="fur"||(part.value("native_index_enabled",false)&&part.value("lookup_part_id",json(nullptr))==id);
        if(!index||!part.contains("birth_defect")||!part.at("birth_defect").is_boolean()||
           !part.contains("native_definition_type")||!part.at("native_definition_type").is_number_integer())continue;
        ++known[k];
        if(part.at("birth_defect")==true||part.at("native_definition_type")!=0){
            ++busy[k];
            if(part.at("birth_defect")==false&&part.at("native_definition_type")!=0)
                result["traits"][string(slot_names[k])+":"+to_string(id)].push_back(name);
        }
    }
    for(unsigned k=0;k<10;++k){
        if(sides[k].size()>1)result["asymmetric"].push_back(slot_names[k]);
        const bool complete=known[k]==(beta_bilateral_slot(k)?2:1);
        const char* status=busy[k]?"occupied":complete&&sides[k].size()==1?"open":"unknown";
        result[status].push_back(slot_names[k]);
    }
    return result;
}

json observe_evolution(json& s,const DailyPlanConfig& cfg,const json& previous,const json& evidence){
    need(s.at("game_build_id")==string(beta_build_27561992)&&s.at("complete")==true&&s.at("house_scene_ready")==true&&
        s.at("snapshot_kind")=="live_house"&&s.at("source").at("executable_sha256")==string(beta_executable_sha256(beta_build_27561992)),
        "Evolution requires a complete, matching House observation");
    const string save=s.at("save_id");
    const int day=s.at("day");
    need(day>=0&&cfg.husbandry.value("save_id",save)==save&&cfg.rules.game_build_id==beta_build_27561992,"Evolution scope mismatch");
    const auto opt=settings(cfg);
    const auto campaign=s.value("campaign_identity",opt.value("campaign",""));
    if(opt.contains("campaign"))need(opt.at("campaign")==campaign,"Campaign mismatch");
    const json scope={{"save_id",save},{"campaign",campaign},{"build",s.at("game_build_id")},
        {"catalog",s.value("catalog_annotation",json::object()).value("catalog_version","")}};
    const bool init=previous.is_null();
    json state=init?json{{"schema",1},{"scope",scope},{"day",day},{"revision",0},
        {"members",json::object()},{"holds",json::object()},{"events",json::array()},{"seen",json::array()}}:previous;
    need(state.at("schema")==1&&state.at("scope")==scope&&state.at("day")<=day&&state.at("members").is_object()&&
        state.at("holds").is_object()&&state.at("events").is_array(),"Review changed save, catalog or rollback");
    const int prior=state.at("day");
    auto& members=state.at("members");
    auto& holds=state.at("holds");
    auto seen=state.at("seen").get<IDs>();
    const auto known=seen;
    auto wanted=targets(cfg.policy);
    for(const auto& key:opt.value("targets",IDs{}))wanted.insert(key);
    IDs rooms,ids,natives;
    const auto planner=planner_settings(s,cfg.planner);
    for(const auto& r:planner.rooms)if(r.role=="mutation"||r.role=="mutation_fight")rooms.insert(r.id);
    map<string,string> owner;
    for(const auto& [id,m]:members.items())need(owner.emplace(m.at("native").get<string>(),id).second,"Ledger native collision");
    for(const auto& [id,h]:holds.items())need(members.contains(id)&&members.at(id).at("native")==h.at("native")&&h.at("parts").is_array(),"Broken hold identity");
    bool overlap=false;
    for(const auto& c:s.at("cats")){
        const string id=c.at("id"),native=c.at("native_id64");
        need(!id.empty()&&!native.empty()&&ids.insert(id).second&&natives.insert(native).second,"Ambiguous evolution identity");
        need((!owner.contains(native)||owner.at(native)==id)&&(!members.contains(id)||members.at(id).at("native")==native),
            "Evolution identity changed");
        if(members.contains(id)&&!c.at("stray").get<bool>())overlap=true;
    }
    need(members.empty()||overlap,"No shared campaign identities");
    if(init&&s.contains("evolution")){
        need(s.at("evolution").value("ready",false),"Unverified runtime protection");
        holds=s.at("evolution").at("holds");
        for(const auto& [id,item]:holds.items())need(ids.contains(id)&&item.contains("native"),"Missing protected archive identity");
    }
    const auto reviews=evidence.value("reviews",json::array());
    IDs reviewed;
    for(const auto& r:reviews){
        const string id=r.at("id");
        need(!init&&reviewed.insert(id).second&&ids.contains(id)&&holds.contains(id)&&r.at("native_id64")==holds.at(id).at("native")&&
            r.at("revision")==state.at("revision")&&r.at("day")==day&&prior==day&&r.at("confirm")==true,
            "Stale or unconfirmed evolution review");
        const string op=r.at("op");
        need(op=="release"||op=="retain","Unknown evolution review");
        if(op=="release")holds.erase(id);else holds[id]["retained"]=true;
    }
    const auto births=evidence.value("at_retention",json::object());
    const auto trips=evidence.value("returns",json::object());
    for(auto& c:s.at("cats")){
        const string id=c.at("id"),native=c.at("native_id64");
        const auto room=c.value("room_id",json(nullptr));
        if(holds.contains(id))need(holds.at(id).at("native")==native,"Prior hold identity changed");
        const bool inside=!c.at("stray").get<bool>()&&c.value("location_kind","")=="room"&&
            c.value("in_adventure_box",true)==false&&room.is_string();
        const bool alive=c.at("alive");
        if(!inside&&!members.contains(id)&&!holds.contains(id))continue;
        const auto now=physical(c.at("physical_parts"));
        const auto slots=evolution_slots(c.at("physical_parts"));
        const auto old=members.value(id,json::object());
        need(old.empty()||old.at("alive")==true||!alive,"Dead identity reappeared");
        if(reviewed.contains(id))need(inside&&old.at("inside")==true&&old.at("room")==room&&old.at("physical")==now&&
            old.at("alive")==alive,"Recheck the current occupant before releasing");
        const bool continuous=!old.empty()&&old.at("inside")==true&&old.at("seen").get<int>()>=day-1;
        json last=old.value("physical",json::object());
        const bool retained=births.contains(id),returned=trips.contains(id);
        need(!retained||!returned,"Inconsistent arrival evidence");
        if(retained||returned){
            const auto& fact=(retained?births:trips).at(id);
            need(fact.at("native_id64")==native&&fact.at("day")==day&&fact.at("save_id")==save,"Wrong event identity");
            if(retained&&old.empty())last=physical(fact.at("physical_parts"));
        }
        const bool unchanged=!old.empty()&&old.at("physical")==now&&old.at("seen")==day&&old.at("inside")==inside;
        const bool gap=!old.empty()&&day-old.at("seen").get<int>()>1;
        if(inside&&(!unchanged||gap)){
            IDs changes;
            json sides=json::object();
            for(const auto& [side,v]:now.items())if(!last.contains(side)||last.at(side)!=v)
                sides[side]={{"before",last.value(side,json(nullptr))},{"after",v}};
            if((!sides.empty()||gap||retained)&&!init){
                const string cause=returned?"adventure_return":retained&&old.empty()?"post_retention":
                    old.empty()?"first_observed":gap?"gap":!continuous?"return_unverified":prior==day?"same_day":"overnight";
                for(const auto& [part,names]:slots.at("traits").items()){
                    if(none_of(names.begin(),names.end(),[&](const auto& name){return sides.contains(name.template get<string>());}))continue;
                    if(wanted.contains(part)||(!known.contains(part)&&opt.value("hold_new",true))||
                       !slots.at("asymmetric").empty()||gap)changes.insert(part);
                }
                if(retained&&old.empty())for(const auto& [part,names]:slots.at("traits").items())
                    if(wanted.contains(part))changes.insert(part);
                const bool conflict=gap||!slots.at("unknown").empty()||(now.size()!=last.size()&&!last.empty());
                if(!changes.empty()||conflict){
                    const bool first=!holds.contains(id);
                    if(first)holds[id]={{"native",native},{"since",day},{"parts",json::array()},{"origin",room}};
                    auto all=holds.at(id).at("parts").get<IDs>();
                    all.insert(changes.begin(),changes.end());
                    holds[id]["parts"]=all;
                    holds[id]["review_unknown"]=conflict||holds[id].value("review_unknown",false);
                    state["events"].push_back({{"id",id},{"native",native},{"day",day},{"cause",sides.empty()&&retained?"present_at_retention":cause},{"from",old.value("room",room)},
                        {"prior_room_effects",old.value("effects",json(nullptr))},{"prior_injured",old.value("injured",json(nullptr))},
                        {"injured",c.value("injured",json(nullptr))},{"room",room},{"sides",sides},
                        {"held_parts",changes},{"alive",alive},{"review_unknown",conflict}});
                }
            }
        }
        if(inside)for(const auto& [part,unused]:slots.at("traits").items())seen.insert(part);
        const bool exploring=inside&&rooms.contains(room.get<string>());
        members[id]={{"native",native},{"seen",day},{"physical",inside?now:old.value("physical",now)},{"inside",inside},{"alive",alive},{"room",room},
            {"entered",exploring?(continuous&&old.at("room")==room&&old.value("entered",-1)>=0?old.at("entered").get<int>():day):-1}};
        members[id]["injured"]=c.value("injured",json(nullptr));
        if(inside)for(const auto& r:s.at("rooms"))if(r.at("id")==room)
            members[id]["effects"]=r.value("effects",json::array());
        if(holds.contains(id)){
            auto& h=holds.at(id);
            h["status"]=!alive?"lost":!inside?"away":exploring?"evacuate":"observed_outside";
            if(inside&&!exploring&&alive&&!h.contains("first_outside"))h["first_outside"]=day;
            protect(c,h.value("review_unknown",false)?"review_unknown":"discovery");
        }
    }
    for(auto& [id,h]:holds.items())if(!ids.contains(id))h["status"]="missing";
    state["seen"]=seen;
    state["day"]=day;
    if(init||state!=previous)state["revision"]=state.at("revision").get<unsigned>()+1;
    s["evolution"]={{"ready",true},{"day",day},{"revision",state.at("revision")},{"holds",holds},{"recent",json::array()}};
    for(const auto& [id,m]:members.items())if(m.at("entered")>=0&&ids.contains(id))
        s["evolution"]["entries"][id]=day-m.at("entered").get<int>();
    for(const auto& e:state.at("events"))if(e.at("day")==day)s["evolution"]["recent"].push_back(e);
    return state;
}

void persist_evolution(json& s,const DailyPlanConfig& cfg,const filesystem::path& directory){
    const auto opt=settings(cfg);
    if(!opt.value("enabled",false)||s.at("save_id")!=cfg.husbandry.at("save_id"))return;
    try{
        const string id=s.at("save_id");
        need(!directory.empty()&&id.ends_with(".sav")&&id.size()>4&&id.size()<110&&
            id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==id.size()-4,
            "Invalid evolution ledger directory");
        const auto dir=directory/id, file=dir/"observations.json";
        json old=nullptr;
        if(filesystem::exists(dir)){
            ifstream in(file);
            need(bool(in),"Missing evolution ledger");
            old=json::parse(in);
        }
        const auto state=observe_evolution(s,cfg,old);
        if(state!=old)write_json(file,state);
    }catch(const exception& e){
        s["evolution"]={{"ready",false},{"error",e.what()}};
        s["management_ready"]=false;
        for(auto& c:s.at("cats")){protect(c,"ledger_unavailable");c["user_protected"]=true;}
    }
}
}
