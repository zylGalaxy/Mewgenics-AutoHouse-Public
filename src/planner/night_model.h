#pragma once
#include "autohouse/beta_inheritance.h"
#include "autohouse/monte_carlo.h"

namespace autohouse::night {
using nlohmann::json;
struct Room {
    PlanningRoom selection;
    std::string house_type;
    unsigned observed_population=0;
    double comfort=0.,aversion=0.;
    bool prevent=false,allow_same_sex=false;
    BetaInheritance inheritance;
    std::optional<std::map<std::string,double>> initial_active;
};
struct Resident {const Cat* cat;const json* raw;std::string forced_passive;bool mature=true;};
// Conditional on one sampled side and source draw. Return a known ID only
// if every admissible definition/defect state selects that same parent.
std::optional<std::string> certain_part(const Resident& mom,const Resident& dad,unsigned slot,
    double coi,const BetaInheritance& environment,double side_draw,double source_draw);
struct Match {unsigned a,b;std::string event;double weight;};
struct Competition {
    std::vector<Resident> population;
    std::vector<std::vector<double>> scores;
    double comfort_factor=0.;
};
struct Child {
    BirthCandidate candidate;
    std::vector<bool> lower,upper;
    bool all7=false;
    bool in_policy=true;
    double native_coi=0.;
    bool skill_donor_lower=false,skill_donor_upper=false;
    double disorder_attempt=0.;
    std::set<std::string> active,passive;
    std::array<std::string,10> inherited;
    std::array<bool,10> unresolved{};
    unsigned resolved_from_one_parent=0;
};
struct Night {
    std::vector<Child> children;
    BirthSelection selected;
    std::map<std::string,unsigned> generated_count,event_count,twin_count;
    unsigned total_events=0,total_twins=0;
};
std::map<std::string,Room> read_rooms(const json& snapshot,const RuleSet& rules);
std::map<std::string,Competition> prepare(const std::map<std::string,Room>& rooms,
    const std::map<std::string,std::vector<Resident>>& occupants);
Night simulate(const std::map<std::string,Room>& rooms,const std::map<std::string,Competition>& competitions,
    const std::vector<PlanningRoom>& selection_rooms,const RuleSet& rules,const Policy& policy,const json& assets,
    unsigned sample,unsigned seed,bool descendants);
}
