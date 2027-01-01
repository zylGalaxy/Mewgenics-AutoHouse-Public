#pragma once
#include "autohouse/domain.h"

namespace autohouse {
inline constexpr std::array<const char*,15> beta_physical_slots{"fur","body","head","tail","leg_left","leg_right",
    "arm_left","arm_right","eye_left","eye_right","brow_left","brow_right","ear_left","ear_right","mouth"};
inline constexpr std::array<unsigned,15> beta_logical_slots{4,1,0,2,6,6,5,5,7,7,8,8,9,9,3};
inline constexpr std::array<unsigned,10> beta_first_side{2,1,3,14,0,6,4,8,10,12};
bool beta_bilateral_slot(unsigned logical) noexcept;
// Build 27136843 conditional inheritance primitives. Candidate generation,
// forced passive inheritance and post-generation defects are separate stages.
struct BetaInheritance {
    std::array<double,17> parameters{.2,.02,.05,.15,.15,.02,1.,1.,0.,1.,1.,0.,1.,1.,0.,0.,0.};
    bool suppress_new_disorder = false;
    bool prefer_higher_stats = false;
    const RuleSet* enhancements = nullptr;
};
BetaInheritance beta_inheritance_from_json(const nlohmann::json& room);
bool beta_room_blocks_births(const nlohmann::json& room);
// Archived snapshots predating enhancements use the original native rules.
bool require_beta_enhancement_match(const nlohmann::json& snapshot, const RuleSet& rules);
nlohmann::json beta_enhancement_settings(const RuleSet& rules, bool enabled = true);
std::set<std::uint32_t> beta_parental_mutation_ids(const nlohmann::json& first, const nlohmann::json& second,
    unsigned logical, const std::set<std::uint32_t>& targets);
std::uint32_t beta_protected_mutation_id(const std::set<std::uint32_t>& donors,
    const std::set<std::uint32_t>& original_ids);
int apply_prefer_higher_stat(int selected, int first, int second, bool enabled) noexcept;
// The native unlock-filtered startup pool is snapshot evidence, not a static
// catalog assumption. Missing evidence stays unknown. None slots are excluded.
std::optional<std::map<std::string,double>> beta_initial_active_distribution(const nlohmann::json& snapshot);
double beta_parent_probability(double maternal_weight, double paternal_weight);
double beta_stat_maternal_probability(int maternal, int paternal, const BetaInheritance& environment);
// AC280 / AD400: only a non-null native resource definition participates in
// mutation/defect bias. This is resource presence, not a guessed ID range.
double beta_part_maternal_probability(bool maternal_definition, bool maternal_defect,
    bool paternal_definition, bool paternal_defect, double native_coi,
    const BetaInheritance& environment);
double beta_new_disorder_attempt(double native_coi, const BetaInheritance& environment);
// AC540 -> 966CD0 drops an active ID's trailing ASCII upgrade digits before
// choosing a parental slot. Passive tiers are separate and are not stripped.
std::string beta_inherited_active_id(std::string id);
const std::string* beta_preferred_parental_skill(const std::vector<std::string>& first,
    const std::vector<std::string>& second, const std::set<std::string>& targets, bool passive);
// AD400 copies the other slot from a parent with tier-two SkillShare. Later
// native writes can replace this passive, and the inherited tier is one.
std::string beta_skill_share_passive(const nlohmann::json& slots);
// Conditional on a successful attempt: choose a parent, then one non-None
// native slot. The empty key is a consumed attempt with no inherited skill.
std::map<std::string,double> beta_skill_draw(const std::vector<std::string>& maternal,
    const std::vector<std::string>& paternal, bool maternal_has_class, bool paternal_has_class,
    const BetaInheritance& environment, bool passive);
}
