#include "autohouse/breeding.h"
#include "autohouse/beta_target.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;
namespace {
using SkillState=std::set<std::string>;
std::map<SkillState,double> skill_states(const std::set<std::string>& a,const std::set<std::string>& b,
    const std::vector<double>& attempts,unsigned capacity,const std::set<std::string>& targets,bool favor_targets) {
    std::set<std::string> pool=a;pool.insert(b.begin(),b.end());pool.erase("None");pool.erase("");
    if(favor_targets) {
        std::set<std::string> wanted;
        for(const auto& id:pool) if(targets.contains(id)) wanted.insert(id);
        if(!wanted.empty()) pool=std::move(wanted);
    }
    std::map<SkillState,double> states{{{},1.}};
    for(const double chance:attempts) {
        if(!std::isfinite(chance)||chance<0.||chance>1.) throw std::runtime_error("Invalid skill attempt probability");
        std::map<SkillState,double> next;
        for(const auto& [state,p]:states) {
            if(pool.empty()||state.size()>=capacity) {next[state]+=p;continue;}
            next[state]+=p*(1.-chance);
            for(const auto& id:pool) {auto child=state;child.insert(id);next[child]+=p*chance/static_cast<double>(pool.size());}
        }
        states=std::move(next);
    }
    return states;
}
double all_skills(const std::map<SkillState,double>& states,const SkillState& wanted) {
    double result=0.;
    for(const auto& [state,p]:states)
        if(std::includes(state.begin(),state.end(),wanted.begin(),wanted.end())) result+=p;
    return result;
}
std::map<std::string,double> marginal_skills(const SkillState& a,const SkillState& b,
    const std::map<SkillState,double>& states) {
    std::map<std::string,double> result;
    for(const auto& id:a) if(!id.empty()&&id!="None") result[id]=0.;
    for(const auto& id:b) if(!id.empty()&&id!="None") result[id]=0.;
    for(const auto& [state,p]:states)
        for(const auto& id:state) result[id]+=p;
    return result;
}
}
std::map<std::string,double> predict_skills(const std::set<std::string>& a,const std::set<std::string>& b,
    const std::vector<double>& attempts,unsigned capacity,const std::set<std::string>& targets,bool favor_targets) {
    return marginal_skills(a,b,skill_states(a,b,attempts,capacity,targets,favor_targets));
}
std::optional<double> predict_all7(const Cat& a, const Cat& b, const RuleSet& rules) {
    double result=1.;
    for (int i=0;i<7;++i) {
        if (!a.base_stats[i]||!b.base_stats[i]) return std::nullopt;
        double chance=0.;
        for(const auto& [delta,p]:rules.stat_delta_pool) {
            const bool good_a=static_cast<long long>(*a.base_stats[i])+delta>=7,good_b=static_cast<long long>(*b.base_stats[i])+delta>=7;
            chance+=p*(rules.prefer_higher_stats?(good_a||good_b?1.:0.):
                rules.parent_a_probability*(good_a?1.:0.)+(1.-rules.parent_a_probability)*(good_b?1.:0.));
        }
        result*=chance;
    }
    return result;
}
json predict_disorders(const Cat& a,const Cat& b,std::optional<double> coi,const RuleSet& rules) {
    if(coi&&(!std::isfinite(*coi)||*coi<0.||*coi>1.)) throw std::runtime_error("Invalid offspring COI");
    if(!a.disorders_known||!b.disorders_known) {
        auto known_a=a,known_b=b;known_a.disorders.clear();known_b.disorders.clear();
        known_a.disorders_known=known_b.disorders_known=true;
        auto result=predict_disorders(known_a,known_b,coi,rules);
        result["inherited_probabilities"]=nullptr;result["probability_of_free_slot"]=nullptr;
        result["new_disorder_probability"]=Probability{0.,result["new_disorder_attempt"]["upper"].get<double>()}.json();
        return result;
    }
    using State=std::set<std::string>;
    std::map<State,double> states{{{},1.}};
    for(const auto* parent:{&a,&b}) {
        std::map<State,double> next;
        for(const auto& [state,p]:states) {
            if(parent->disorders.empty()) {next[state]+=p;continue;}
            next[state]+=p*(1.-rules.disorder_inherit_attempt);
            for(const auto& id:parent->disorders) {
                auto child=state;child.insert(id);
                next[child]+=p*rules.disorder_inherit_attempt/static_cast<double>(parent->disorders.size());
            }
        }
        states=std::move(next);
    }
    double room=0.;std::map<std::string,double> inherited;
    for(const auto& [state,p]:states) {
        if(state.size()<2) room+=p;
        for(const auto& id:state) inherited[id]+=p;
    }
    auto risk=[&](double f){return std::clamp(std::max(rules.disorder_floor,rules.disorder_coi_slope*f+rules.disorder_offset),0.,1.);};
    const double lo=coi?risk(*coi):std::min(risk(0.),risk(1.));
    const double hi=coi?lo:std::max(risk(0.),risk(1.));
    return {{"inherited_probabilities",inherited},{"probability_of_free_slot",room},
        {"new_disorder_attempt",Probability{lo,hi}.json()},
        {"new_disorder_probability",Probability{room*lo,room*hi}.json()}};
}
bool beta_room_allows_birth(unsigned first_sex, unsigned second_sex, bool allow_same_sex) {
    return first_sex <= 2 && second_sex <= 2 &&
        (first_sex != second_sex || first_sex == 2 || allow_same_sex);
}

std::optional<bool> beta_room_birth_pair(const Cat& a, const Cat& b, bool allow_same_sex) {
    if (a.id == b.id || a.alive == false || b.alive == false ||
        a.breeding_eligible == false || b.breeding_eligible == false ||
        (a.fertility && *a.fertility <= 0.) || (b.fertility && *b.fertility <= 0.)) return false;
    if (a.sex_code && b.sex_code && *a.sex_code <= 2 && *b.sex_code <= 2 &&
        !beta_room_allows_birth(*a.sex_code, *b.sex_code, allow_same_sex)) return false;
    const auto first = a.compatibility.find(b.id), second = b.compatibility.find(a.id);
    if ((first != a.compatibility.end() && first->second <= 0.) ||
        (second != b.compatibility.end() && second->second <= 0.)) return false;
    if (!a.sex_code || !b.sex_code || *a.sex_code > 2 || *b.sex_code > 2 ||
        a.alive != true || b.alive != true || a.breeding_eligible != true || b.breeding_eligible != true ||
        first == a.compatibility.end() || second == b.compatibility.end() ||
        !std::isfinite(first->second) || !std::isfinite(second->second)) return std::nullopt;
    return true;
}

bool protected_special_breeder(const Cat& cat, const json& assets) {
    if (cat.breeding_type != BreedingType::special) return false;
    const auto& protected_cats = assets.at("protected_cats");
    const auto it = protected_cats.find(cat.id);
    return it != protected_cats.end() && std::any_of(it->begin(), it->end(), [](const json& reason) {
        return reason != "asset_library_not_initialized" && !reason.get_ref<const std::string&>().starts_with("unknown_");
    });
}

bool breeding_pair_in_policy(const Cat& a, const Cat& b, const Policy& policy, const json& assets) {
    return !policy.simplify_breeding_types ||
        (a.breeding_type != BreedingType::unknown && b.breeding_type != BreedingType::unknown &&
         ((a.breeding_type == BreedingType::ordinary && b.breeding_type == BreedingType::ordinary) ||
          protected_special_breeder(a, assets) || protected_special_breeder(b, assets)));
}

std::vector<BreedingCandidate> breeding_candidates(const House& house,const Policy& policy,
    const RuleSet& rules,double stimulation,std::optional<bool> native_allow_same_sex) {
    if(!std::isfinite(stimulation))throw std::runtime_error("Invalid stimulation");
    const auto assets=analyze_assets(house,policy);
    const auto& active_targets=rules.target_active_ids.empty()?policy.valuable_skills:rules.target_active_ids;
    const auto& passive_targets=rules.target_passive_ids.empty()?policy.valuable_passives:rules.target_passive_ids;
    const bool native_beta=!beta_executable_sha256(rules.game_build_id).empty();
    const bool favor_active=rules.prefer_target_skills && (!native_beta || !rules.target_active_ids.empty());
    const bool favor_passive=rules.prefer_target_skills && (!native_beta || !rules.target_passive_ids.empty());
    std::vector<BreedingCandidate> results;
    const std::vector<double> active_attempts{rules.active_attempt_1(stimulation),rules.active_attempt_2(stimulation)};
    const std::vector<double> passive_attempts{rules.passive_attempt(stimulation)};
    for(std::size_t i=0;i<house.cats.size();++i) for(std::size_t j=i+1;j<house.cats.size();++j) {
        const auto& a=house.cats[i];const auto& b=house.cats[j];
        if(a.stray||b.stray||!a.housed()||!b.housed())continue;
        const bool donor_exception=policy.simplify_breeding_types &&
            (protected_special_breeder(a,assets)||protected_special_breeder(b,assets));
        const bool simplify=policy.simplify_breeding_types&&!donor_exception;
        if (native_allow_same_sex && !breeding_pair_in_policy(a, b, policy, assets)) continue;
        const auto compatible = native_allow_same_sex ? beta_room_birth_pair(a, b, *native_allow_same_sex) :
            ordinary_pair(a, b, simplify);
        if(compatible==false)continue;
        BreedingCandidate pair{i,j,compatible,donor_exception};
        // All profiles and the per-skill marginals share the exact same draws.
        const auto active=skill_states(a.skills,b.skills,active_attempts,rules.active_capacity,active_targets,favor_active);
        const auto passive=skill_states(a.passives,b.passives,passive_attempts,rules.passive_capacity,passive_targets,favor_passive);
        pair.body.reserve(policy.profiles.size());
        pair.complete.reserve(policy.profiles.size());
        for(const auto& p:policy.profiles) {
            const auto body=predict_profile(a,b,p,rules);
            pair.body.push_back(body);
            const double skills=all_skills(active,p.skills),passives=all_skills(passive,p.passives);
            const bool unknown_skills=!p.skills.empty()&&(!a.skills_known||!b.skills_known);
            const bool unknown_passives=!p.passives.empty()&&(!a.passives_known||!b.passives_known);
            pair.complete.push_back({unknown_skills||unknown_passives?0.:body.lower*skills*passives,
                body.upper*(unknown_skills?1.:skills)*(unknown_passives?1.:passives)});
        }
        if(a.skills_known&&b.skills_known)pair.active=marginal_skills(a.skills,b.skills,active);
        if(a.passives_known&&b.passives_known)pair.passive=marginal_skills(a.passives,b.passives,passive);
        if(policy.all7)pair.all7=predict_all7(a,b,rules);
        results.push_back(std::move(pair));
    }
    return results;
}

json analyze_breeding(const House& input,const Policy& policy,const RuleSet& rules,double stimulation,
    std::optional<bool> native_allow_same_sex) {
    if(!std::isfinite(stimulation)) throw std::runtime_error("Invalid stimulation");
    House house=input;apply_rules(house,rules);
    Kinship kinship(house.pedigree),native_kinship(house.pedigree,true);
    json candidates=json::array();unsigned unknown=0;
    for(const auto& pair:breeding_candidates(house,policy,rules,stimulation,native_allow_same_sex)){
        const auto& a=house.cats[pair.a];const auto& b=house.cats[pair.b];
        const auto first=a.compatibility.find(b.id),second=b.compatibility.find(a.id);
        const auto compatible=pair.compatible;
        if(!compatible)++unknown;
        const auto coi=kinship.between(a.id,b.id);
        const auto native_coi=house.native_pedigree_verified?native_kinship.between(a.id,b.id):std::nullopt;
        json profiles=json::object(),complete_profiles=json::object();
        for(size_t k=0;k<policy.profiles.size();++k){
            const auto& id=policy.profiles[k].id;
            profiles[id]=pair.body[k].json();
            complete_profiles[id]=pair.complete[k].json();
        }
        json item={{"parent_a",a.id},{"parent_b",b.id},{"confirmed_compatible",compatible?json(*compatible):json(nullptr)},
            {"protected_donor_exception",pair.donor_exception},
            {"compatibility_a_to_b",first==a.compatibility.end()?json(nullptr):json(first->second)},
            {"compatibility_b_to_a",second==b.compatibility.end()?json(nullptr):json(second->second)},
            {"offspring_coi",coi?json(*coi):json(nullptr)},
            {"native_offspring_coi",native_coi?json(*native_coi):json(nullptr)},
            {"disorders",predict_disorders(a,b,coi,rules)},
            {"profile_body_probabilities_given_birth",profiles},
            {"profile_with_skills_probabilities_given_birth",complete_profiles},
            {"active_skill_probabilities",pair.active},{"passive_probabilities",pair.passive},
            {"parental_defect_slot_mass",json::array()}, {"birth_probability",nullptr}};
        for(int slot=0;slot<10;++slot) {
            auto mass=[](const PartDistribution& parts){double sum=0.;for(const auto& [id,p]:parts) sum+=p;return sum;};
            const double lower=rules.parent_a_probability*mass(a.defect_parts[slot])+(1.-rules.parent_a_probability)*mass(b.defect_parts[slot]);
            const double known=rules.parent_a_probability*a.defect_known_mass[slot]+(1.-rules.parent_a_probability)*b.defect_known_mass[slot];
            item["parental_defect_slot_mass"].push_back(Probability{lower,std::min(1.,lower+1.-known)}.json());
        }
        if(native_coi) item["native_model_disorders"]=predict_disorders(a,b,native_coi,rules);
        if(!a.skills_known||!b.skills_known) item["active_skill_probabilities"]=nullptr;
        if(!a.passives_known||!b.passives_known) item["passive_probabilities"]=nullptr;
        if(policy.all7)item["all7_inheritance_probability"]=pair.all7?json(*pair.all7):json(nullptr);
        candidates.push_back(std::move(item));
    }
    json natural_selection=json::array();
    if(policy.all7) {
        std::vector<std::size_t> ranked;
        for(std::size_t i=0;i<candidates.size();++i) if(candidates[i]["confirmed_compatible"]==true&&!candidates[i]["all7_inheritance_probability"].is_null()) ranked.push_back(i);
        std::stable_sort(ranked.begin(),ranked.end(),[&](auto i,auto j){
            return candidates[i]["all7_inheritance_probability"].template get<double>()>candidates[j]["all7_inheritance_probability"].template get<double>();
        });
        for(auto i:ranked) natural_selection.push_back({{"parent_a",candidates[i]["parent_a"]},{"parent_b",candidates[i]["parent_b"]},
            {"conditional_all7_probability",candidates[i]["all7_inheritance_probability"]}});
    }
    return {{"all7_natural_selection",natural_selection},{"model","build-bound approximate inheritance; conditional on birth"},{"game_build_id",rules.game_build_id},
        {"rules_status",rules.status},{"hypothetical_enhancements",rules.prefer_higher_stats||rules.protect_parental_target_mutations||rules.prefer_target_skills},
        {"stimulation",stimulation},{"candidate_count",candidates.size()},{"unknown_compatibility_count",unknown},{"candidates",candidates},
        {"assumptions",{"Equal parental and left/right selection unless RuleSet supplies weights; stimulation-specific part competition is uncalibrated.",
            "Skill pool is the union of unique parental IDs; attempts draw with replacement; duplicates consume attempts.",
            "All7 uses independent parental base stats and the configured stat-delta pool (default: no spontaneous changes).",
            "Profile body probabilities exclude new COI-dependent physical defects; unknown reset pools produce intervals.",
            "Native COI uses the verified game missing-ancestor fallback, separately from conservative pedigree-supported COI.",
            "Parental defect mass is a risk proxy, not final physical-defect probability. Disorders are a separate process.",
            "Missing sex/orientation/role mappings remain unknown, never inferred from raw numbers.",
            "No native birth-rate calibration or automatic room allocation (M3). Enhancements here are offline scenarios only."}}};
}
}
