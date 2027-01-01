#pragma once
#include "autohouse/domain.h"

namespace autohouse {
enum class ActionKind { trash_dead_cat, clean_poop, move_cat, accept_stray, discard_live_cat };
struct Action {
    std::string id;
    ActionKind kind;
    std::string subject_id, target_room;
    std::vector<std::string> depends_on;
    std::string source_room;
};
struct ActionPlan {
    std::string save_id, state_version;
    long long day = 0;
    bool preview_only = true;
    std::vector<Action> actions;
    std::string game_build_id, executable_sha256;
    bool manual_reviewed_moves = false;
};
struct ActionResult { bool success = false; std::string message; };
class IGameAdapter {
public:
    virtual ~IGameAdapter() = default;
    virtual bool is_house_ready() const = 0;
    virtual bool is_game_thread() const = 0;
    virtual bool supports(ActionKind kind) const = 0;
    // Explicitly reviewed native moves may use M1 readiness while the
    // automatic breeding model remains uncalibrated. Default is fail-closed.
    virtual bool supports_reviewed_moves() const { return false; }
    // Verified M1 cleanup may run independently of automatic planning readiness.
    // Adapters must opt in and still report support for each cleanup action.
    virtual bool supports_m1_cleanup() const { return false; }
    virtual House snapshot() = 0;
    // Mandatory native-side room/protection/capacity/object validation; no default bypass.
    virtual ActionResult validate(const Action& action,const House& current) const = 0;
    virtual ActionResult execute(const Action& action) = 0;
    virtual ActionResult verify_transition(const Action& action,const House& before,const House& after) const = 0;
};
ActionPlan plan_cleanup(const House& house,bool cleanup_dead=true,const Policy& policy={},bool cleanup_poop=false,
    const std::optional<std::set<std::string>>& managed_rooms=std::nullopt);
nlohmann::json validate_action_plan(const ActionPlan& plan);
nlohmann::json execute_plan(IGameAdapter& adapter,const ActionPlan& plan,const Policy& policy);
nlohmann::json action_plan_json(const ActionPlan& plan);
}
