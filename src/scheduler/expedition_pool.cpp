#include "autohouse/expedition_pool.h"
#include <set>
#include "autohouse/return_facts.h"
#include <map>
#include <algorithm>
#include <cmath>
namespace autohouse {
using nlohmann::json;
using IdSet=std::set<std::string>;

json observe_box_membership(const json& slots,const json& members,const json& owners,bool gate){
    if(!slots.is_array()||slots.size()!=4||!members.is_array()||members.size()>4||!owners.is_object())
        throw std::runtime_error("Invalid box observation");
    IdSet placed,attached,owned;
    for(const auto& id:slots)if(!id.is_null()&&
        (!id.is_string()||id==""||!placed.insert(id.get<std::string>()).second))
        throw std::runtime_error("Invalid or duplicate box slot");
    for(const auto& id:members)if(!id.is_string()||id==""||!attached.insert(id.get<std::string>()).second)
        throw std::runtime_error("Invalid or duplicate box member");
    for(const auto& [id,flag]:owners.items())if(flag.get<bool>())owned.insert(id);
    if(placed!=attached||placed!=owned)throw std::runtime_error("Box slots, membership and cat rooms disagree");
    return {{"consistent",true},{"slots",slots},{"members",members},{"gate_f0",gate},
            {"capacity",4},{"free",4-placed.size()},{"transfer_enabled",false}};
}

void locate_expedition_pool(json& journal,const json& geometry) {
    // Work in native world coordinates. Never place a cat inside the box or
    // between its walls and a grid when there is no usable exterior space.
    using Rect=std::array<double,4>;
    const auto box=geometry.at("box").get<Rect>();
    const auto rooms=geometry.at("rooms").get<std::map<std::string,Rect>>();
    double edge=box[0]-6.;
    for(const auto& [id,r]:rooms)if(r[2]<6.&&r[3]>0.)edge=std::max(edge,r[1]);
    const double left=edge+.55,right=box[0]-.75;
    if(!(left<=right&&box[0]<box[1]&&box[2]<box[3])||!std::isfinite(left)||!std::isfinite(right))
        throw std::runtime_error("No safe gap beside AdventureBox");
    auto& members=journal.at("members");
    unsigned i=0;
    const auto columns=1u+static_cast<unsigned>(std::floor((right-left)/.65));
    const auto rows=(members.size()+columns-1)/columns;
    const double pitch=rows>1?std::min(.65,4.55/static_cast<double>(rows-1)):0.;
    for(auto& member:members) {
        const auto& home=rooms.at(member.at("origin").get<std::string>());
        const auto center=geometry.at("centers").at(member.at("id").get<std::string>()).get<std::array<double,2>>();
        if(!(center[0]>=home[0]&&center[0]<=home[1]&&center[1]>=home[2]&&center[1]<=home[3]))
            throw std::runtime_error("Candidate not standing in original room");
        const double x=columns==1?.5*(left+right):right-(right-left)*(i%columns)/(columns-1);
        member["center"]=center;
        member["stage"]={x,1.+pitch*(i/columns)};
        ++i;
    }
}

json review_pool_request(const json& status,const json& request,std::uint64_t now) {
    if(status.at("preview_only")!=false||request.at("request_id").get<std::string>().empty()||
       !request.at("expires").is_number_unsigned()||request.at("expires")<now||request.at("expires")>now+30000)
        throw std::runtime_error("Expired or read-only request");
    for(const auto* field:{"session_id","save_id","day","state_version","preview_id"})
        if(request.at(field)!=status.at(field))throw std::runtime_error("Stale expedition request");
    const bool pick=request.at("op")=="pick",unpick=request.at("op")=="unpick";
    const bool inspect=request.at("op")=="inspect"||request.at("op")=="verify_card";
    if(pick||unpick||inspect){
        const bool initial=status.at("phase")=="preview"&&status.at("journal").is_null();
        const auto& journal=status.at("journal");
        const auto& id=request.at("cat_id");
        if(!status.value("box_enabled",false)||!id.is_string()||id==""||
           (!initial&&(status.at("phase")!="choosing"||!journal.value("individual",false)||
             request.at("previous_request")!=status.at("request_id")||status.at("pending")!=nullptr))||
           request.at("slots")!=(initial?status.at("box_preview").at("slots"):journal.at("box_slots")))
            throw std::runtime_error("Refresh individual selection");
        const auto& slots=request.at("slots");
        if(slots.size()!=4||!slots.is_array()||(pick&&std::find(slots.begin(),slots.end(),nullptr)==slots.end()))
            throw std::runtime_error("No usable box slot");
        const bool present=std::find(slots.begin(),slots.end(),id)!=slots.end();
        bool owned=false;
        if(!initial)for(const auto& member:journal.at("members"))
            if(member.at("id")==id&&member.at("native_id64")==request.at("native_id64")&&member.at("claimed")==true)
                owned=true;
        if(present!=owned||(!inspect&&unpick!=present)||status.at("box_preview").at("existing").contains(id.get<std::string>()))
            throw std::runtime_error("Not an owned selection");
        auto report=status.at("preview");
        for(const auto& row:status.at("preview").at("pool")){
            if(row.at("id")!=id||row.at("native_id64")!=request.at("native_id64"))continue;
            if(pick&&row.contains("breeding_risk")){
                if(!status.value("right_strip",false)||request.value("confirmed_risk","")!=row.at("breeding_risk").get<std::string>())
                    throw std::runtime_error("Confirm breeding risk before picking");
                report["confirmed_risk_id"]=id;
            }
            report["pool"]=json::array({row});
            return report;
        }
        throw std::runtime_error("Not a current candidate");
    }
    const bool box=request.at("op")=="box",recall=request.at("op")=="recall";
    if((box||recall)&&!status.value("box_enabled",false))throw std::runtime_error("Box transfer disabled");
    if(recall&&(status.at("phase")!="choosing"||!status.at("journal").contains("box_slots")))
        throw std::runtime_error("No confirmed box batch");
    if(recall||request.at("op")=="return"){
        if(!status.at("journal").is_object()||status.at("phase")=="returned")
            throw std::runtime_error("No active gathering");
        return nullptr;
    }
    const auto& selected=request.at("selected");
    if((!box&&request.at("op")!="stage")||status.at("phase")!="preview"||!status.at("journal").is_null()||
       !selected.is_array()||selected.empty()||selected.size()>512)
        throw std::runtime_error("No reviewed selection");
    std::map<std::string,std::string> wanted;
    for(const auto& row:selected){
        const auto native=row.at("native_id64").get<std::string>();
        if(native.empty()||!wanted.emplace(row.at("id").get<std::string>(),native).second)
            throw std::runtime_error("Duplicate or unknown identity");
    }
    auto result=status.at("preview");
    if(box){
        const auto& state=status.at("box_preview");
        for(const auto& [id,native]:state.at("existing").items()){
            if(!wanted.contains(id))continue;
            if(wanted.at(id)!=native.get<std::string>())throw std::runtime_error("Existing occupant changed");
            wanted.erase(id);
        }
        if(wanted.empty()||wanted.size()>state.at("free").get<size_t>())
            throw std::runtime_error("No new selection or insufficient slots");
    }
    auto& pool=result.at("pool");
    json subset=json::array();
    for(const auto& member:pool){
        const auto id=member.at("id").get<std::string>();
        if(!wanted.contains(id))continue;
        if(member.contains("breeding_risk"))throw std::runtime_error("Individual confirmation required");
        if(member.at("native_id64")!=wanted.at(id))throw std::runtime_error("Changed native identity");
        subset.push_back(member);
        wanted.erase(id);
    }
    if(!wanted.empty())throw std::runtime_error("Selection outside reviewed pool");
    pool=std::move(subset);
    return result;
}

json begin_expedition_pool(const json& snapshot,const json& report) {
    if(report.at("session_id")!=snapshot.at("source").at("session_id")||
       report.at("state_version")!=snapshot.at("state_version")||report.at("pool").empty()||
       !report.at("pool").is_array()||!report.at("daily_plan").is_object())
        throw std::runtime_error("No current reviewed expedition pool");
    json journal={{"schema_version",1},{"save_id",report.at("save_id")},{"day",report.at("day")},
        {"game_build_id",report.at("game_build_id")},{"session_id",report.at("session_id")},
        {"state_version",report.at("state_version")},{"members",json::array()},{"phase","staging"}};
    const auto parents=report.at("planned_parents").get<IdSet>();
    for(const auto& entry:report.at("pool")) {
        const auto id=entry.at("id").get<std::string>();
        const auto& cats=snapshot.at("cats");
        const auto it=std::find_if(cats.begin(),cats.end(),[&](const json& c){return c.at("id")==id;});
        if(entry.contains("breeding_risk")&&(report.at("pool").size()!=1||report.value("confirmed_risk_id","")!=id))
            throw std::runtime_error("Cannot stage a breeding reserve");
        if(it==cats.end()||parents.contains(id)||report.at("protected").contains(id)||
           (entry.contains("native_id64")&&it->at("native_id64")!=entry.at("native_id64"))||
           it->at("room_id")!=entry.at("origin")||it->at("expedition_eligible")!=true||
           it->at("in_adventure_box")!=false||it->at("retired")!=false||it->at("is_kitten")!=false)
            throw std::runtime_error("Pool eligibility changed: "+id);
        journal["members"].push_back({{"id",id},{"origin",entry.at("origin")},
            {"native_id64",it->at("native_id64")},{"claimed",false}});
        auto& before=journal["members"].back()["before_staging"];
        before["facts"]=return_facts(*it);
        for(const auto* key:{"injured","retired","breeding_eligible","expedition_eligible"})
            if(it->contains(key)&&it->at(key).is_boolean())before[key]=it->at(key);
        if(it->contains("lifecycle")&&it->at("lifecycle").is_object()){
            const auto& life=it->at("lifecycle");
            for(const auto* key:{"class_id","level"})if(life.contains(key))before[key]=life.at(key);
        }
    }
    if(inspect_expedition_pool(snapshot,journal).at("home").size()!=journal.at("members").size())
        throw std::runtime_error("Expected all candidates at home");
    return journal;
}

json inspect_expedition_pool(const json& snapshot,const json& journal) {
    if(journal.at("schema_version")!=1||journal.at("save_id")!=snapshot.at("save_id")||
       journal.at("day")!=snapshot.at("day")||journal.at("game_build_id")!=snapshot.at("game_build_id")||
       journal.at("session_id")!=snapshot.at("source").at("session_id")||
       ((!snapshot.value("transfer_projection",false)||snapshot.contains("snapshot_kind"))&&
        (snapshot.at("complete")!=true||snapshot.at("snapshot_kind")!="live_house"))||!journal.at("members").is_array())
        throw std::runtime_error("Expedition pool belongs to another observation");
    const auto tracking=snapshot.value("runtime_task_tracking",json::object());
    if(tracking.value("in_scope",false)&&!tracking.at("ready").get<bool>())
        throw std::runtime_error("Unresolved task protection");
    const auto tasks=tracking.value("protected_ids",IdSet{});
    IdSet seen,rooms;
    for(const auto& room:snapshot.at("rooms"))rooms.insert(room.at("id").get<std::string>());
    std::map<std::string,const json*> cats;
    for(const auto& c:snapshot.at("cats"))if(!cats.emplace(c.at("id"),&c).second)
        throw std::runtime_error("Duplicate resident ID");
    json result={{"home",json::array()},{"outside",json::array()},{"selected",json::array()},
        {"untouched",json::array()},{"blocked",json::array()}};
    for(const auto& member:journal.at("members")) {
        const auto id=member.at("id").get<std::string>();
        const auto origin=member.at("origin").get<std::string>();
        if(!seen.insert(id).second||origin=="Floor1_Small"||!rooms.contains(origin)||
           !member.at("native_id64").is_string()||member.at("native_id64")=="")
            throw std::runtime_error("Invalid expedition journal");
        const auto classify=[&]()->const char* {
            if(!cats.contains(id))return "blocked";
            const auto& c=*cats.at(id);
            if(c.at("native_id64")!=member.at("native_id64"))return "blocked";
            if(c.at("in_adventure_box")==true&&c.at("room_id")=="AdventureBox")return "selected";
            if(c.at("in_adventure_box")!=false||c.at("alive")!=true||c.at("stray")!=false||
               c.at("native_resident_history")!=true||c.at("user_protected")!=false||
                c.value("locked",false)||c.contains("evolution_hold")||tasks.contains(id))return "blocked";
            if(c.at("room_id")==origin&&c.at("location_kind")=="room")return "home";
            if(!member.at("claimed").get<bool>())return "untouched";
            if(c.at("room_id").is_null()&&c.at("location_kind")=="outside_or_unassigned")return "outside";
            return "blocked";
        };
        result[classify()].push_back(id);
    }
    return result;
}
namespace {
bool contains_id(const json& list,const std::string& id) {
    return std::find(list.begin(),list.end(),id)!=list.end();
}
}
namespace {
json box_roster(const json& snapshot){
    json roster=json::object(),owners=json::object();
    for(const auto& c:snapshot.at("cats")){
        auto id=c.at("id").get<std::string>();
        if(roster.contains(id)||!c.at("native_id64").is_string()||c.at("native_id64")==""||
           c.at("in_adventure_box")!=(c.at("room_id")=="AdventureBox"))
            throw std::runtime_error("Invalid box resident");
        owners[id]=c.at("in_adventure_box");
        roster[id]={c.at("native_id64"),c.at("room_id"),c.at("location_kind")};
    }
    const auto& box=snapshot.at("expedition_box");
    const auto& tasks=snapshot.at("runtime_task_tracking");
    if(tasks.at("in_scope")!=true||tasks.at("ready")!=true||box.at("transfer_enabled")!=true)
        throw std::runtime_error("Box mode requires live task tracking");
    const auto observed=observe_box_membership(box.at("slots"),box.at("members"),owners,box.at("gate_f0").get<bool>());
    if(box.at("consistent")!=true||box.at("free")!=observed.at("free")||box.at("capacity")!=4||
       snapshot.at("collection").at("ready")!=true||snapshot.at("house_scene_ready")!=true)
        throw std::runtime_error("Box or protection unavailable");
    return roster;
}
}
void bind_box_batch(json& journal,const json& snapshot){
    const auto& box=snapshot.at("expedition_box");
    if(box.at("gate_f0")!=true||box.at("free").get<size_t>()<journal.at("members").size())
        throw std::runtime_error("Box closed or insufficient slots");
    journal["roster"]=box_roster(snapshot);
    journal["box_slots"]=box.at("slots");
    journal["entered"]=json::array();
    journal["recalled"]=json::array();
    journal["remaining"]=json::array();
    for(const auto& m:journal.at("members"))journal["remaining"].push_back(m.at("id"));
}

json next_box_step(const json& actual,json& journal,bool recall,std::string& awaiting){
    const auto view=inspect_expedition_pool(actual,journal);
    auto roster=box_roster(actual);
    const auto& box=actual.at("expedition_box");
    const auto& slots=box.at("slots");
    auto expected=journal.at("box_slots");
    json confirmed;
    if(!awaiting.empty()){
        const bool back=journal.at("phase")=="recalling";
        const auto& old=journal.at("roster").at(awaiting);
        const auto& now=roster.at(awaiting);
        if(old[0]!=now[0]||!contains_id(view.at(back?"home":"selected"),awaiting))
            throw std::runtime_error("Unconfirmed box transfer: "+awaiting);
        for(size_t i=0;i<4;++i){
            if(back&&expected[i]==awaiting)expected[i]=nullptr;
            if(!back&&slots[i]==awaiting&&expected[i].is_null())expected[i]=awaiting;
        }
        confirmed=now;
        roster.at(awaiting)=old;
    }
    if(slots!=expected||roster!=journal.at("roster"))throw std::runtime_error("Unrelated room or box change");
    if(!awaiting.empty()){
        const bool back=journal.at("phase")=="recalling";
        journal.at("roster").at(awaiting)=std::move(confirmed);
        journal["box_slots"]=slots;
        journal[back?"recalled":"entered"].push_back(awaiting);
        if(!back)journal["remaining"].erase(journal["remaining"].begin());
        awaiting.clear();
    }
    if(!view.at("blocked").empty()||!view.at("untouched").empty()||!view.at("outside").empty())
        throw std::runtime_error("Batch placement or protection changed");
    for(auto& m:journal.at("members")){
        auto id=m.at("id").get<std::string>();
        if(journal.contains("target")&&journal.at("target")!=id)continue;
        if(recall?(!contains_id(journal.at("entered"),id)||contains_id(journal.at("recalled"),id)):
           m.at("claimed").get<bool>())continue;
        const auto& cats=actual.at("cats");
        const auto& c=*std::find_if(cats.begin(),cats.end(),[&](const json& row){return row.at("id")==id;});
        const auto tracking=actual.value("runtime_task_tracking",json::object());
        if(tracking.at("protected_ids").is_array()==false||
           !contains_id(view.at(recall?"selected":"home"),id)||c.at("alive")!=true||c.at("stray")!=false||
           c.at("user_protected")!=false||c.value("locked",false)||c.contains("evolution_hold")||tracking.value("protected_ids",IdSet{}).contains(id)||
           (!recall&&(box.at("gate_f0")!=true||box.at("free")==0||c.at("expedition_eligible")!=true||
           c.at("injured")!=false||c.at("retired")!=false||c.at("is_kitten")!=false||c.at("birth_defects")!=json::array())))
            throw std::runtime_error("Box transfer no longer allowed: "+id);
        awaiting=id;
        m["claimed"]=true;
        journal["phase"]=recall?"recalling":"boxing";
        return {{"observation",view},{"member",m}};
    }
    return {{"observation",view},{"member",nullptr}};
}
json next_expedition_step(const json& actual,json& journal,bool returning,std::string& awaiting) {
    const auto view=inspect_expedition_pool(actual,journal);
    if(!awaiting.empty()) {
        // Ctrl+F9 can queue a return while the previous staging transfer is
        // still pending. Its expected destination is recorded in the journal.
        const auto& phase=journal.at("phase");
        if(phase!="staging"&&phase!="returning")throw std::runtime_error("Unexpected pending pool phase");
        if(!contains_id(view.at(phase=="returning"?"home":"outside"),awaiting)&&!contains_id(view.at("selected"),awaiting))
            throw std::runtime_error("Unexpected post-transfer location: "+awaiting);
        awaiting.clear();
    }
    if(!returning&&(!view.at("blocked").empty()||!view.at("untouched").empty()))
        throw std::runtime_error("Eligibility or placement changed; return staged cats first");
    auto& members=journal.at("members");
    bool unresolved=false;
    for(auto& member:members) {
        const auto id=member.at("id").get<std::string>();
        if(returning) {
            if(!contains_id(view.at("outside"),id))continue;
            if(member.value("return_requested",false)) {
                unresolved=true;
                continue;
            }
            member["return_requested"]=true;
        } else {
            if(member.at("claimed")==true||!contains_id(view.at("home"),id))continue;
            const auto& cats=actual.at("cats");
            const auto& cat=*std::find_if(cats.begin(),cats.end(),[&](const json& c){return c.at("id")==id;});
            if(cat.at("expedition_eligible")!=true||cat.at("retired")!=false||cat.at("injured")!=false||
               cat.at("birth_defects")!=json::array())throw std::runtime_error("Candidate changed: "+id);
        }
        member["claimed"]=true;
        journal["phase"]=returning?"returning":"staging";
        awaiting=id;
        return {{"observation",view},{"member",member}};
    }
    if(unresolved)throw std::runtime_error("Return already requested; verify outstanding cats manually");
    return {{"observation",view},{"member",nullptr}};
}
}
