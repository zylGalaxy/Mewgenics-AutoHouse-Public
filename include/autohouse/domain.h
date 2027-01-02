#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace autohouse {
inline constexpr std::array<const char*, 10> slot_names{
    "head", "body", "tail", "mouth", "texture", "arms", "legs", "eyes", "eyebrows", "ears"};
using PartDistribution = std::map<std::string, double>;
enum class Sex { unknown, male, female, neutral };
enum class BreedingType { unknown, ordinary, special };
std::string beta_inherited_active_id(std::string id);
struct Cat {
    std::string id, name, room_id;
    std::optional<bool> alive, breeding_eligible, expedition_eligible;
    bool disposal_blocked = false, managed = true;
    bool retired = false, locked = false, stray = false;
    Sex sex = Sex::unknown;
    BreedingType breeding_type = BreedingType::unknown;
    std::optional<int> age;
    std::optional<double> fertility, libido, aggression;
    std::optional<unsigned> sex_code;
    std::optional<double> sexuality_raw;
    std::optional<bool> can_sire, can_bear;
    std::optional<std::set<Sex>> attracted_to;
    std::array<PartDistribution, 10> defect_parts;
    std::array<double, 10> defect_known_mass{};
    nlohmann::json physical_parts = nlohmann::json::array();
    std::array<PartDistribution, 10> parts;
    std::array<std::optional<int>, 7> base_stats;
    std::set<std::string> skills, passives, disorders;
    std::set<std::string> displayed_skills, displayed_passives;
    bool skills_known = true, passives_known = true, disorders_known = true;
    std::map<std::string, double> compatibility; // C(this, other), never mirrored.
    std::string native_id64;
    bool in_adventure_box = false;
    std::optional<bool> injured, kitten;
    bool needs_care() const { return injured==true || kitten==true; }
    bool housed() const {
        return !in_adventure_box&&!room_id.empty()&&room_id!="AdventureBox"&&room_id!="HousePipe";
    }
};
struct Ancestor {
    std::string id;
    std::optional<std::string> parent_a, parent_b;
    bool confirmed_founder = false;
    std::optional<double> own_coi;
    std::optional<double> native_coi;
};
struct PoopPickup {
    std::string room_id;
    bool locked = true;
};
struct Profile {
    std::string id;
    std::array<std::set<std::string>, 10> allowed;
    std::set<std::string> skills, passives;
    unsigned minimum_carriers = 2, minimum_breeders = 2, minimum_young = 2;
    int young_max_age = 7;
};
struct Policy {
    bool all7 = false, simplify_breeding_types = true;
    bool discard_nonstandard_breeding = true, discard_redundant_live = false;
    bool asset_library_initialized = false;
    std::set<std::string> valuable_skills, valuable_passives, protected_ids;
    std::array<std::set<std::string>, 10> valuable_parts;
    std::vector<Profile> profiles;
    bool protect_all7_routes=false,plan_all7_routes=false;
    bool outcross_all7=false;
    bool dual_all7=false;
    int lineage_target=0;
    bool squad_first=false;
    bool sustain_squad=false;

    bool allows_live_discard(BreedingType type) const {
        if (type == BreedingType::unknown) return false;
        if (simplify_breeding_types && type == BreedingType::special)
            return discard_nonstandard_breeding;
        return discard_redundant_live;
    }
};
struct RuleSet {
    std::string game_build_id, executable_sha256, status = "uncalibrated_model";
    double birth_reset_probability = 0.2;
    double parent_a_probability = 0.5;
    bool prefer_higher_stats = false, protect_parental_target_mutations = false, prefer_target_skills = false;
    std::set<std::string> target_active_ids, target_passive_ids;
    std::array<std::set<std::uint32_t>,10> target_mutation_ids;
    // Explicit pools/weights only. Missing pools yield probability intervals.
    std::array<PartDistribution, 10> reset_pools;
    std::array<std::map<std::string, double>, 10> part_selection_weights;
    std::array<double, 2> active_attempt_base{.20, .02}, active_attempt_slope{.025, .005};
    double passive_attempt_base = .05, passive_attempt_slope = .01;
    double disorder_inherit_attempt = .15, disorder_floor = .02, disorder_coi_slope = .4, disorder_offset = -.06;
    unsigned active_capacity = 4, passive_capacity = 2;
    // Optional model of spontaneous base-stat changes; default is inheritance only.
    std::map<int, double> stat_delta_pool{{0, 1.}};
    std::map<unsigned, Sex> sex_codes;
    double active_attempt_1(double stimulation) const;
    double active_attempt_2(double stimulation) const;
    double passive_attempt(double stimulation) const;
};
struct House {
    std::string save_id, version, source_kind, game_build_id, executable_sha256;
    long long day = 0;
    bool live = false, planning_ready = false;
    bool native_pedigree_verified = false;
    std::vector<Cat> cats;
    std::vector<Ancestor> pedigree;
    std::map<std::string, PoopPickup> poop_pickups;
    bool squad_seen=false;
};
House house_from_json(const nlohmann::json& input);
Policy policy_from_json(const nlohmann::json& input);
RuleSet rules_from_json(const nlohmann::json& input);
void apply_rules(House& house, const RuleSet& rules);
Profile profile_from_cat(const Cat& cat, std::string id);
nlohmann::json profile_to_json(const Profile& profile);
}
