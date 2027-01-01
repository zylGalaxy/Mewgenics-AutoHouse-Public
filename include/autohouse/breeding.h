#pragma once
#include "autohouse/genetics.h"

namespace autohouse {
std::map<std::string,double> predict_skills(const std::set<std::string>& a, const std::set<std::string>& b,
    const std::vector<double>& attempts, unsigned capacity, const std::set<std::string>& targets = {}, bool favor_targets = false);
std::optional<double> predict_all7(const Cat& a, const Cat& b, const RuleSet& rules);
bool beta_room_allows_birth(unsigned first_sex, unsigned second_sex, bool allow_same_sex);
std::optional<bool> beta_room_birth_pair(const Cat& a, const Cat& b, bool allow_same_sex);
bool protected_special_breeder(const Cat& cat, const nlohmann::json& assets);
bool breeding_pair_in_policy(const Cat& a, const Cat& b, const Policy& policy, const nlohmann::json& assets);
// Indices refer to the supplied, rule-normalized house. Preserve parent order.
struct BreedingCandidate {
    std::size_t a,b;
    std::optional<bool> compatible;
    bool donor_exception;
    std::vector<Probability> body,complete;
    std::map<std::string,double> active,passive;
    std::optional<double> all7;
};
std::vector<BreedingCandidate> breeding_candidates(const House& house,const Policy& policy,
    const RuleSet& rules,double stimulation,std::optional<bool> native_allow_same_sex);
nlohmann::json analyze_breeding(const House& house, const Policy& policy, const RuleSet& rules, double stimulation,
    std::optional<bool> native_allow_same_sex = std::nullopt);
nlohmann::json predict_disorders(const Cat& a,const Cat& b,std::optional<double> coi,const RuleSet& rules);
}
