#include "autohouse/actions.h"
#include "autohouse/genetics.h"
#include <algorithm>

namespace autohouse {
using nlohmann::json;
namespace {
const char* name(ActionKind kind) {
    switch(kind) {
    case ActionKind::trash_dead_cat:return "TrashDeadCat";
    case ActionKind::clean_poop:return "CleanPoop";
    case ActionKind::move_cat:return "MoveCat";
    case ActionKind::accept_stray:return "AcceptStray";
    case ActionKind::discard_live_cat:return "DiscardLiveCat";
    }
    return "Unknown";
}
bool same_identity(const House& current,const ActionPlan& plan,const IGameAdapter& adapter) {
    const bool reviewed=plan.manual_reviewed_moves&&adapter.supports_reviewed_moves();
    const bool cleanup=!plan.actions.empty()&&adapter.supports_m1_cleanup()&&std::all_of(plan.actions.begin(),plan.actions.end(),[](const Action& action) {
        return action.kind==ActionKind::trash_dead_cat||action.kind==ActionKind::clean_poop;
    });
    return current.live&&(current.planning_ready||reviewed||cleanup)&&current.save_id==plan.save_id&&current.day==plan.day&&
        current.game_build_id==plan.game_build_id&&current.executable_sha256==plan.executable_sha256;
}
std::string cat_precondition(const House& current,const Action& a,const Policy& policy) {
    if(a.kind==ActionKind::clean_poop) {
        const auto pickup=current.poop_pickups.find(a.subject_id);
        if(pickup==current.poop_pickups.end()) return "Poop pickup no longer exists";
        if(pickup->second.locked||pickup->second.room_id.empty()||pickup->second.room_id!=a.source_room)
            return "Poop pickup source/protection precondition changed";
        return {};
    }
    const auto cat=std::find_if(current.cats.begin(),current.cats.end(),[&](const Cat& c){return c.id==a.subject_id;});
    if(cat==current.cats.end()) return "Cat no longer exists";
    if(cat->disposal_blocked && (a.kind==ActionKind::trash_dead_cat || a.kind==ActionKind::discard_live_cat)) return "Collection protection blocks disposal";
    if(cat->locked||policy.protected_ids.contains(cat->id)) return "Cat is manually protected";
    if(a.kind==ActionKind::move_cat&&(cat->alive!=true||cat->stray||cat->room_id!=a.source_room)) return "Move source/alive/resident precondition changed";
    if(a.kind==ActionKind::trash_dead_cat&&(cat->alive!=false||cat->stray||!cat->housed()||cat->room_id!=a.source_room))
        return "Dead resident or source room changed";
    if(a.kind==ActionKind::discard_live_cat) {
        if(cat->alive!=true||cat->stray||!asset_removal_blocker(current,policy,cat->id).empty()) return "Alive-unknown or protected breeding stock";
        if(!policy.allows_live_discard(cat->breeding_type)) return "Live discard policy disabled/unknown";
    }
    if(a.kind==ActionKind::accept_stray&&(!cat->stray||cat->alive!=true)) return "Cat is not a confirmed living stray";
    return {};
}
}
json validate_action_plan(const ActionPlan& plan) {
    std::set<std::string> seen,cat_ids,pickup_ids;
    for(const auto& a:plan.actions) {
        if(std::string(name(a.kind))=="Unknown") return {{"valid",false},{"reason","Unknown action kind"}};
        if(a.id.empty()||a.subject_id.empty()||!seen.insert(a.id).second) return {{"valid",false},{"reason","Duplicate/empty action or subject ID"}};
        auto& subjects=a.kind==ActionKind::clean_poop?pickup_ids:cat_ids;
        if(!subjects.insert(a.subject_id).second) return {{"valid",false},{"reason","Conflicting actions for one subject"}};
        if(a.kind==ActionKind::move_cat&&(a.target_room.empty()||a.target_room==a.source_room)) return {{"valid",false},{"reason","Move lacks a changed target room"}};
        if((a.kind==ActionKind::clean_poop||a.kind==ActionKind::trash_dead_cat)&&a.source_room.empty())
            return {{"valid",false},{"reason","Cleanup lacks a source room"}};
        for(const auto& d:a.depends_on) if(!seen.contains(d)||d==a.id) return {{"valid",false},{"reason","Dependencies must precede actions"}};
    }
    return {{"valid",true}};
}
json action_plan_json(const ActionPlan& plan) {
    json actions=json::array();
    for(const auto& a:plan.actions) actions.push_back({{"id",a.id},{"kind",name(a.kind)},
        {"subject_id",a.subject_id},{"source_room",a.source_room},{"target_room",a.target_room},{"depends_on",a.depends_on}});
    return {{"save_id",plan.save_id},{"state_version",plan.state_version},{"day",plan.day},
        {"game_build_id",plan.game_build_id},{"executable_sha256",plan.executable_sha256},
        {"preview_only",plan.preview_only},{"actions",actions}};
}
json execute_plan(IGameAdapter& adapter,const ActionPlan& plan,const Policy& policy) {
    json results=json::array();std::string expected_version=plan.state_version;
    auto stop=[&](const std::string& reason){return json{{"success",false},{"reason",reason},{"results",results},{"refresh_required",true},{"preview_only",plan.preview_only}};};
    try {
        if(plan.preview_only) return stop("Offline plans are preview only");
        if(plan.save_id.empty()||plan.state_version.empty()||plan.game_build_id.empty()||plan.executable_sha256.empty()) return stop("Plan lacks live identity/fingerprint");
        const auto syntax=validate_action_plan(plan);if(syntax["valid"]!=true) return stop(syntax["reason"]);
        if(plan.manual_reviewed_moves)for(const auto& action:plan.actions)
            if(action.kind!=ActionKind::move_cat)return stop("Reviewed-move scope cannot execute other action kinds");
        if(!adapter.is_game_thread()||!adapter.is_house_ready()) return stop("Game thread/House unavailable");
        for(const auto& a:plan.actions) if(!adapter.supports(a.kind)) return stop(std::string("Native binding unavailable: ")+name(a.kind));
        auto current=adapter.snapshot();
        if(!same_identity(current,plan,adapter)||current.version!=expected_version) return stop("Initial live identity/version mismatch");
        for(const auto& a:plan.actions) {const auto reason=cat_precondition(current,a,policy);if(!reason.empty()) return stop(reason);}
        for(const auto& a:plan.actions) {
            if(!adapter.is_game_thread()||!adapter.is_house_ready()) return stop("Game thread/House unavailable");
            if(!adapter.supports(a.kind)) return stop("Native capability changed during execution");
            current=adapter.snapshot();
            if(!same_identity(current,plan,adapter)||current.version!=expected_version) return stop("Live state changed outside this execution");
            const auto reason=cat_precondition(current,a,policy);if(!reason.empty()) return stop(reason);
            const auto valid=adapter.validate(a,current);if(!valid.success) return stop(valid.message);
            const auto result=adapter.execute(a);
            results.push_back({{"action_id",a.id},{"success",result.success},{"message",result.message},{"verified",false}});
            if(!result.success) return stop("Native action failed; remaining actions stopped");
            if(!adapter.is_game_thread()||!adapter.is_house_ready()) return stop("House lost after action");
            const auto after=adapter.snapshot();
            if(!same_identity(after,plan,adapter)||after.version.empty()||after.version==expected_version) return stop("Action did not publish a fresh live state");
            const auto verified=adapter.verify_transition(a,current,after);
            if(!verified.success) return stop("Unexpected transition: "+verified.message);
            results.back()["verified"]=true;expected_version=after.version;
        }
        return {{"success",true},{"results",results},{"final_state_version",expected_version},{"refresh_required",false},{"preview_only",false}};
    } catch(const std::exception& e) {return stop(std::string("Adapter exception: ")+e.what());}
}
}
