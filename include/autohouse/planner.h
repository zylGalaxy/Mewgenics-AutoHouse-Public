#pragma once
#include "autohouse/breeding.h"
#include <functional>

namespace autohouse {
// Input is a set of independent, single-hop resident moves before dependency assignment.
std::optional<nlohmann::json> order_room_moves(const nlohmann::json& moves,
    std::map<std::string,unsigned> counts,const std::map<std::string,unsigned>& capacities);
// All room properties here are explicit offline assumptions, never native IDs/effects.
struct PlanningRoom {
    std::string id, role = "manual";
    unsigned capacity = 0, pair_capacity = 0;
    bool safe = false, breeding = false;
    double stimulation = 0.;
    std::string exemption = "unknown", evidence;
    std::optional<bool> native_allow_same_sex;
};
struct PlannerSettings {
    struct Competition {
        double comfort, aversion;
        unsigned population;
    };
    std::map<std::string,Competition> competition;
    std::map<std::string,std::map<std::string,double>> kinship;
    std::optional<unsigned> search_move_budget;
    int stock=-1,demand=-1,residents=-1;
    std::set<std::string> discovery_holds;
    bool adaptive_rooms=false, separate_mutations=false;
    std::vector<PlanningRoom> rooms;
    unsigned seed = 1, iterations = 2000, greedy_passes = 3, top_k = 8;
    double temperature = 1., cooling = .995;
    std::set<std::string> safe_ids, task_ids;
    // Derived only from the observed task ledger, never from planner preferences.
    nlohmann::json task_frontiers=nlohmann::json::array();
    std::set<std::string> managed_rooms() const;
    // Scoring and removal must protect these cats. Movement uses the original
    // manual locks and separately enforces safe destinations.
    Policy with_stock_protection(Policy policy) const;
};
PlannerSettings planner_settings(const nlohmann::json& snapshot, const nlohmann::json& input);
// No save/native adapter dependencies. Archived and partial observations remain preview only.
nlohmann::json plan_rooms(const House& house, const Policy& policy, const RuleSet& rules,
    const PlannerSettings& settings);

struct BirthCandidate {
    std::string id, room_id, event_id;
    std::array<int,7> base_stats{};
    nlohmann::json target_traits;
    std::optional<double> native_inbreeding_coefficient = std::nullopt;
};
struct BirthSelection {
    bool known = false;
    std::vector<std::string> retained_ids;
    std::string evidence;
};
// Receives the whole joint sample, including non-target competitors and twins.
// A future verified rules implementation owns grouping/ranking/ties/exemption interaction.
using BirthSelector = std::function<BirthSelection(const std::vector<BirthCandidate>&,
    const std::vector<PlanningRoom>&)>;
BirthSelection select_births(const std::vector<BirthCandidate>& candidates,
    const std::vector<PlanningRoom>& rooms, const BirthSelector& selector = {});
// Static interpretation of build 27136843's candidate pruning. The permutation
// must contain the complete sample exactly once, in its post-shuffle order.
// This predicts selection conditional on the supplied sample/room evidence;
// it does not claim calibrated candidate generation or night acceptance.
unsigned kitten_limit_27561992(std::string_view house_type,unsigned residents,unsigned candidates);
BirthSelection select_births_27561992(const std::vector<BirthCandidate>& candidates,
    const std::vector<PlanningRoom>& rooms,const RuleSet& rules,const std::vector<std::string>& shuffled,
    std::string_view house_type,unsigned residents);
BirthSelection select_births_27136843(const std::vector<BirthCandidate>& candidates,
    const std::vector<PlanningRoom>& rooms, const RuleSet& rules,
    const std::vector<std::string>& shuffled_ids);
// Build 27215874 shuffles the remainder independently after setting aside
// the top three for stats. The COI permutation covers only that remainder.
enum class BirthCoiOrder { native_remainder, simulated_complete_sample };
BirthSelection select_births_27215874(const std::vector<BirthCandidate>& candidates,
    const std::vector<PlanningRoom>& rooms, const RuleSet& rules,
    const std::vector<std::string>& stat_shuffled_ids, const std::vector<std::string>& coi_shuffled_ids,
    BirthCoiOrder coi_order = BirthCoiOrder::native_remainder);
}
