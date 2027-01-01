#include "autohouse/reviewed_plan.h"
#include "autohouse/actions.h"
#include "autohouse/planner.h"
#include "autohouse/scheduler.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;
namespace {
const json& row(const json& state,const char* collection,const std::string& id) {
    for(const auto& value:state.at(collection))if(value.at("id")==id)return value;
    throw std::runtime_error("Reviewed move references an absent native object");
}
std::set<std::string> members(const json& state,const std::string& room) {
    return row(state,"rooms",room).at("cat_ids").get<std::set<std::string>>();
}
class ReviewedAdapter final:public IGameAdapter {
    const std::string initial_version_, session_id_;
    json current_,before_action_;
    const ManagementRead& read_;
    const ManagementApply& apply_;
    const PlannerSettings& settings_;
    std::set<std::string> safe_ids_;
    std::string version_;
    unsigned changes_=0;
    const PlanningRoom* room(const std::string& id) const {
        for(const auto& r:settings_.rooms)if(r.id==id)return &r;
        return nullptr;
    }
public:
    ReviewedAdapter(const json& published,const House& house,const Policy& policy,const PlannerSettings& settings,
        const ManagementRead& read,const ManagementApply& apply):initial_version_(house.version),
        session_id_(published.at("source").at("session_id").get<std::string>()),current_(published),
        read_(read),apply_(apply),settings_(settings) {
        version_=initial_version_;
        const auto assets=analyze_assets(house,policy);
        for(auto it=assets.at("protected_cats").begin();it!=assets.at("protected_cats").end();++it)safe_ids_.insert(it.key());
        safe_ids_.insert(settings.safe_ids.begin(),settings.safe_ids.end());
        safe_ids_.insert(settings.task_ids.begin(),settings.task_ids.end());
        for(const auto& cat:house.cats)if(cat.needs_care())safe_ids_.insert(cat.id);
        const auto tracker=published.value("runtime_task_tracking",json::object());
        if(tracker.value("in_scope",false)) {
            if(!tracker.value("ready",false))throw std::runtime_error("Runtime task protection is unavailable for reviewed room moves");
            const auto ids=tracker.at("protected_ids").get<std::set<std::string>>();
            safe_ids_.insert(ids.begin(),ids.end());
        }
    }
    bool is_house_ready() const override {return current_.value("house_scene_ready",false);}
    // The Runtime callback checks thread identity, House and scene readiness
    // on every read/apply. No game pointer crosses this pure interface.
    bool is_game_thread() const override {return true;}
    bool supports(ActionKind kind) const override {return kind==ActionKind::move_cat;}
    bool supports_reviewed_moves() const override {return true;}
    House snapshot() override {
        auto next=read_();
        if(next.at("snapshot_kind")!="live_house"||next.at("complete")!=true||next.at("house_scene_ready")!=true||
            next.at("management_ready")!=true||next.at("source").at("session_id")!=session_id_)
            throw std::runtime_error("Reviewed move lost ready native management session");
        if(!same_gameplay_observation(next,current_))version_=initial_version_+":"+std::to_string(++changes_);
        current_=std::move(next);
        auto result=house_from_json(current_);result.version=version_;return result;
    }
    ActionResult validate(const Action& action,const House& current) const override {
        if(action.kind!=ActionKind::move_cat)return {false,"Only reviewed resident moves are supported"};
        const auto source=room(action.source_room),target=room(action.target_room);
        if(!source||!target||source->role=="manual"||target->role=="manual")return {false,"Manual/unconfigured room cannot participate"};
        if(safe_ids_.contains(action.subject_id)&&!target->safe)return {false,"Protected stock requires a declared safe destination"};
        unsigned count=0;
        for(const auto& c:current.cats)if(!c.stray&&c.room_id==target->id)++count;
        if(count>=target->capacity)return {false,"Reviewed target capacity has no vacancy"};
        const auto& cat=row(current_,"cats",action.subject_id);
        if(cat.value("in_adventure_box",true)||cat.value("location_kind","")!="room")return {false,"Adventure/auxiliary cats are not reviewed room moves"};
        return {true,{}};
    }
    ActionResult execute(const Action& action) override {
        before_action_=current_;
        try {
            apply_({{"kind","MoveCat"},{"subject_id",action.subject_id},{"target_room",action.target_room}});
            return {true,{}};
        }catch(const std::exception& e){return {false,e.what()};}
    }
    ActionResult verify_transition(const Action& action,const House&,const House&) const override {
        const auto result=verify_reviewed_move_transition(before_action_,current_,json::array({
            {{"subject_id",action.subject_id},{"source_room",action.source_room},{"target_room",action.target_room}}}),true);
        return {result.at("success").get<bool>(),result.value("reason","")};
    }
};
}
json verify_reviewed_move_transition(const json& original,const json& observed,const json& actions,bool allow_cached_comfort) {
    try {
        auto before=original;
        const auto& after=observed;
        std::map<std::string,std::set<std::string>> expected_members;
        for(const auto& r:original.at("rooms"))expected_members[r.at("id").get<std::string>()]=members(original,r.at("id").get<std::string>());
        for(const auto& a:actions) {
            const auto subject=a.at("subject_id").get<std::string>(),source=a.at("source_room").get<std::string>(),target=a.at("target_room").get<std::string>();
            if(!expected_members.contains(source)||!expected_members.contains(target)||!expected_members.at(source).erase(subject))
                throw std::runtime_error("Unexpected native move source membership");
            expected_members.at(target).insert(subject);
            if(row(after,"cats",subject).at("room_id")!=target)throw std::runtime_error("Native move did not reach its destination");
            for(auto& c:before["cats"])if(c.at("id")==subject)c["room_id"]=target;
        }
        bool settling=false;
        for(auto& r:before["rooms"]) {
            const auto id=r.at("id").get<std::string>();const auto& expected=expected_members.at(id);
            const auto& actual=row(after,"rooms",id);
            if(members(after,id)!=expected||actual.at("resident_count")!=expected.size())throw std::runtime_error("Unexpected room membership/population change");
            const auto penalty=[](unsigned n){return static_cast<double>(n>4?n-4:0u);};
            const double old=r.at("native_birth_rules").at("comfort_multiplier").get<double>();
            const double baseline=r.at("native_birth_rules").value("comfort_multiplier_for_population",old);
            const double wanted=baseline+.1*(penalty(r.at("resident_count").get<unsigned>())-penalty(static_cast<unsigned>(expected.size())));
            const double value=actual.at("native_birth_rules").at("comfort_multiplier").get<double>();
            const bool fresh=std::isfinite(value)&&std::abs(value-wanted)<1e-10;
            const bool cached=std::isfinite(value)&&std::abs(value-old)<1e-10;
            if((!fresh&&!cached)||std::abs(actual.at("effective_attributes").at("Comfort").get<double>()-(value-1.)*10.)>1e-9)
                throw std::runtime_error("Unexpected derived population Comfort change");
            settling=settling||!fresh;
            if(r.at("native_birth_rules").contains("comfort_multiplier_for_population")) {
                const auto& rules=actual.at("native_birth_rules");
                if(rules.at("comfort_effect_enum")!=0x1c||std::abs(rules.at("comfort_multiplier_for_population").get<double>()-wanted)>1e-10||
                    rules.at("comfort_cache_matches_population")!=fresh)throw std::runtime_error("Unexpected population Comfort formula readout");
                r["native_birth_rules"]["comfort_multiplier_for_population"]=rules.at("comfort_multiplier_for_population");
                r["native_birth_rules"]["comfort_cache_matches_population"]=rules.at("comfort_cache_matches_population");
            }
            r["cat_ids"]=actual.at("cat_ids");r["resident_count"]=actual.at("resident_count");
            r["effective_attributes"]["Comfort"]=actual.at("effective_attributes").at("Comfort");
            r["native_birth_rules"]["comfort_multiplier"]=value;
        }
        if(!same_gameplay_observation(before,after))throw std::runtime_error("Unrelated gameplay fields changed during native move");
        return {{"success",allow_cached_comfort||!settling},{"cache_settling",settling},
            {"reason",settling&&!allow_cached_comfort?"Native population Comfort cache has not settled":""}};
    }catch(const std::exception& e){return {{"success",false},{"cache_settling",false},{"reason",e.what()}};}
}
json run_reviewed_move_plan(const json& request,const json& published,const ManagementRead& read,const ManagementApply& apply) {
    json result={{"schema_version",1},{"request_id",request.value("request_id","")},{"success",false},
        {"game_writes",false},{"preview_only",true},{"scope","manually reviewed room moves; automatic planning remains independently gated"}};
    bool attempted=false;
    try {
        const auto& context=request.at("planner_context");
        if(context.at("schema_version")!=1||context.at("sequence_feasible")!=true||!context.at("blocked_moves").empty())
            throw std::runtime_error("Reviewed plan has an unsupported/incomplete movement sequence");
        auto probe=request;probe["execute"]=false;
        const auto preflight=run_management_request(probe,published,read,[](const json&){throw std::runtime_error("Preview attempted a write");});
        if(preflight.at("success")!=true)throw std::runtime_error(preflight.value("error","M1 preflight failed"));
        auto policy=policy_from_json(context.at("policy"));
        auto settings=planner_settings(published,context.at("settings"));
        const auto h=house_from_json(published);
        if(context.contains("tasks")) {
            const auto tasks=update_tasks(h,policy,context.at("tasks"));
            const auto ids=task_protection(tasks);settings.task_ids.insert(ids.begin(),ids.end());
        }
        ActionPlan plan;plan.save_id=h.save_id;plan.day=h.day;plan.state_version=h.version;
        plan.game_build_id=h.game_build_id;plan.executable_sha256=h.executable_sha256;
        plan.preview_only=false;plan.manual_reviewed_moves=true;
        for(const auto& a:request.at("actions")) {
            if(a.at("kind")!="MoveCat")throw std::runtime_error("Reviewed plan contains a non-move action");
            plan.actions.push_back({a.at("id").get<std::string>(),ActionKind::move_cat,a.at("subject_id").get<std::string>(),
                a.at("target_room").get<std::string>(),a.at("depends_on").get<std::vector<std::string>>(),a.at("source_room").get<std::string>()});
        }
        const auto syntax=validate_action_plan(plan);
        if(syntax.at("valid")!=true)throw std::runtime_error(syntax.at("reason").get<std::string>());
        const ManagementApply guarded_apply=[&](const json& a){attempted=true;apply(a);};
        ReviewedAdapter adapter(published,h,policy,settings,read,guarded_apply);
        auto predicted=adapter.snapshot();
        // Validate every intermediate capacity and every later subject before
        // the first native action; execute_plan rechecks live state per action.
        for(const auto& a:plan.actions) {
            auto cat=std::find_if(predicted.cats.begin(),predicted.cats.end(),[&](const Cat& c){return c.id==a.subject_id;});
            if(cat==predicted.cats.end()||cat->locked||policy.protected_ids.contains(cat->id)||cat->alive!=true||cat->stray||cat->room_id!=a.source_room)
                throw std::runtime_error("Reviewed move subject/source/protection changed");
            const auto validation=adapter.validate(a,predicted);
            if(!validation.success)throw std::runtime_error(validation.message);
            cat->room_id=a.target_room;
        }
        const bool execute=request.at("execute").get<bool>();
        result["preview_only"]=!execute;result["actions"]=request.at("actions");
        if(execute) {
            const auto outcome=execute_plan(adapter,plan,policy);
            result["success"]=outcome.at("success");result["execution"]=outcome;
            result["requires_settled_transition"]=attempted;
            if(outcome.at("success")!=true)result["error"]=outcome.at("reason");
        }else result["success"]=true;
    }catch(const std::exception& e){result["error"]=e.what();}
    result["game_writes"]=attempted;return result;
}

bool ReviewedMoveBatch::tick(const json& baseline,json& completed,json& result,
    const ManagementRead& read,const ManagementApply& apply) {
    if(stopped) throw std::runtime_error("Move batch stopped");
    stopped=true;
    auto current=read();
    if(completed.empty()) {
        if(!same_gameplay_observation(baseline,current)) throw std::runtime_error("Move baseline changed");
    } else {
        // After a sequence A -> B -> C the cache can legitimately still show B.
        // Validate against the last step first. Never execute from a stale cache.
        const auto recent=verify_reviewed_move_transition(last_before,current,json::array({completed.back()}),true);
        if(recent.at("success")!=true) throw std::runtime_error(recent.at("reason").get<std::string>());
        if(recent.value("cache_settling",false)) {
            if(++settling_reads>5) throw std::runtime_error("Population cache did not settle");
            stopped=false;
            return false;
        }
        settling_reads=0;
        const auto check=verify_reviewed_move_transition(baseline,current,completed,false);
        if(check.at("success")!=true) throw std::runtime_error(check.at("reason").get<std::string>());
        if(completed.size()==request.at("actions").size()) {
            result["execution"]["success"]=true;
            return true;
        }
    }
    const auto& next=request.at("actions").at(completed.size());
    auto one=request;
    one["actions"]=json::array({next});
    // All dependencies were checked in the full preview and the verified prefix above.
    one["actions"][0]["depends_on"]=json::array();
    current["state_version"]=request.at("state_version");
    bool wrote=false;
    const auto step=run_reviewed_move_plan(one,current,[&]{return wrote?read():current;},
        [&](const json& action){wrote=true;result["game_writes"]=true;apply(action);});
    if(!wrote||step.at("success")!=true) throw std::runtime_error(step.value("error","Move failed"));
    result["execution"]["results"].push_back(step.at("execution").at("results").at(0));
    completed.push_back(next);
    last_before=std::move(current);
    stopped=false;
    return false;
}
}
