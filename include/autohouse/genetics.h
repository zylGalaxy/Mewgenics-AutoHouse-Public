#pragma once
#include "autohouse/domain.h"
#include <functional>

namespace autohouse {
struct Probability {
    double lower = 0., upper = 1.;
    bool exact() const;
    nlohmann::json json() const;
};
struct ProfileMatch {
    bool carries_combination = false, stable_combination = false, skills_match = false;
    double slot_match = 0.;
};
ProfileMatch match_profile(const Cat& cat, const Profile& profile);
class Kinship {
public:
    explicit Kinship(const std::vector<Ancestor>& pedigree, bool native_fallback = false);
    std::optional<double> between(const std::string& a, const std::string& b);
private:
    bool native_fallback_ = false;
    std::map<std::string, Ancestor> entries_;
    std::map<std::string, unsigned> depth_;
    std::map<std::pair<std::string,std::string>, std::optional<double>> cache_;
};
// Complete-profile joint probability includes one shared 11-way birth reset.
Probability predict_profile(const Cat& a, const Cat& b, const Profile& profile, const RuleSet& rules);
std::optional<bool> ordinary_pair(const Cat& a, const Cat& b, bool simplify);
// Stop once the requested number of disjoint pairs has been found.
unsigned maximum_ordinary_pairs(const std::vector<const Cat*>& breeders, std::size_t limit);
bool available_donor(const Cat& cat);
nlohmann::json donor_stock(const House& house,const Policy& policy);
std::string stock_loss(const nlohmann::json& before,const nlohmann::json& after);
nlohmann::json analyze_assets(const House& house, const Policy& policy);
// Carrier/donor annotations stay conservative for planning. A live-removal
// decision separately checks hard assets and actual post-removal stock floors.
std::string asset_removal_blocker(const House& house,const Policy& policy,const std::string& cat_id,
    const nlohmann::json* current_assets=nullptr);
}
