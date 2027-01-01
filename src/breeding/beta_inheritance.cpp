#include "autohouse/beta_inheritance.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace autohouse {
std::optional<std::map<std::string,double>> beta_initial_active_distribution(const nlohmann::json& snapshot) {
    if(!snapshot.contains("native_initial_active_pool"))return std::nullopt;
    const auto& pool=snapshot.at("native_initial_active_pool");
    if(pool.at("schema")!=1)throw std::runtime_error("Unsupported initial active pool schema");
    if(!pool.at("known").get<bool>())return std::nullopt;
    if(pool.at("selection")!="D8820 uniform index after excluding existing active IDs"||
        !pool.at("candidate_ids").is_array()||pool.at("candidate_ids").size()>4096)
        throw std::runtime_error("Invalid initial active pool");
    std::map<std::string,double> result;unsigned count=0;
    for(const auto& value:pool.at("candidate_ids")) {
        const auto id=value.get<std::string>();
        if(id.empty()||id.size()>256)throw std::runtime_error("Invalid initial active ID");
        if(id=="None")continue;
        ++result[id];++count;
    }
    if(!count)result[""]=1.;
    else for(auto& [id,p]:result)p/=count;
    return result;
}
BetaInheritance beta_inheritance_from_json(const nlohmann::json& room) {
    const auto& input=room.at("native_inheritance_rules");
    if(input.at("schema")!=1) throw std::runtime_error("Unsupported beta inheritance schema");
    BetaInheritance result;
    result.parameters=input.at("parameters_at_zero_coi").get<std::array<double,17>>();
    for(const double value:result.parameters)
        if(!std::isfinite(value)) throw std::runtime_error("Nonfinite beta inheritance input");
    result.suppress_new_disorder=input.at("suppress_new_disorder").get<bool>();
    return result;
}
bool beta_room_blocks_births(const nlohmann::json& room) {
    const auto& birth = room.at("native_birth_rules");
    if (birth.value("prevent_kittens", false)) return true;
    if (birth.contains("breed_suppression")) return birth.at("breed_suppression").get<bool>();
    const auto effects = room.find("effects");
    if (effects != room.end())
        for (const auto& effect : *effects)
            if (effect.at("id") == "BreedSuppression") return effect.at("value").get<double>() != 0.;
    return false;
}
bool require_beta_enhancement_match(const nlohmann::json& snapshot, const RuleSet& rules) {
    const auto observed = snapshot.value("birth_enhancements", nlohmann::json::object());
    const auto runtime = rules_from_json({{"game_build_id", rules.game_build_id}, {"enhancements", observed}});
    const bool enabled = runtime.prefer_higher_stats;
    if (enabled != rules.prefer_higher_stats)
        throw std::runtime_error("RuleSet prefer_higher_stats differs from Runtime birth enhancement");
    const auto expected = beta_enhancement_settings(rules);
    const auto actual = beta_enhancement_settings(runtime);
    for (const auto* field : {"prefer_target_skills", "target_active_ids", "target_passive_ids",
        "protect_parental_target_mutations", "target_mutation_ids"}) {
        if (actual.at(field) != expected.at(field))
            throw std::runtime_error(std::string("RuleSet differs from the Runtime birth enhancement: ") + field);
    }
    return enabled;
}
nlohmann::json beta_enhancement_settings(const RuleSet& rules, bool enabled) {
    const bool skills = enabled && rules.prefer_target_skills;
    const bool mutations = enabled && rules.protect_parental_target_mutations;
    auto mutation_ids = nlohmann::json::object();
    if (mutations) for (unsigned slot=0;slot<slot_names.size();++slot)
        if (!rules.target_mutation_ids[slot].empty()) mutation_ids[slot_names[slot]]=rules.target_mutation_ids[slot];
    return {{"prefer_higher_stats", enabled && rules.prefer_higher_stats}, {"prefer_target_skills", skills},
        {"target_active_ids", skills ? rules.target_active_ids : std::set<std::string>{}},
        {"target_passive_ids", skills ? rules.target_passive_ids : std::set<std::string>{}},
        {"protect_parental_target_mutations",mutations},{"target_mutation_ids",std::move(mutation_ids)}};
}
bool beta_bilateral_slot(unsigned logical) noexcept { return logical >= 5; }
std::set<std::uint32_t> beta_parental_mutation_ids(const nlohmann::json& first, const nlohmann::json& second,
    unsigned logical, const std::set<std::uint32_t>& targets) {
    std::set<std::uint32_t> donors;
    if (targets.empty()) return donors;
    const auto start = beta_first_side.at(logical);
    const auto end = start + (beta_bilateral_slot(logical) ? 2 : 1);
    for (const auto* parent : {&first,&second}) for (const auto& part : *parent) {
        const auto name = part.at("slot").get_ref<const std::string&>();
        if (std::find(beta_physical_slots.begin()+start,beta_physical_slots.begin()+end,name)==beta_physical_slots.begin()+end)
            continue;
        const auto id = part.at("part_id").get<std::uint32_t>();
        if (targets.contains(id) && part.value("native_index_enabled",true) &&
            part.value("native_definition_type",0u)!=0 && part.value("birth_defect",true)==false) donors.insert(id);
    }
    return donors;
}
std::uint32_t beta_protected_mutation_id(const std::set<std::uint32_t>& donors,
    const std::set<std::uint32_t>& original_ids) {
    for (const auto id : original_ids) if (donors.contains(id)) return id;
    return *donors.begin(); // Caller checked for a qualifying parent.
}
int apply_prefer_higher_stat(int selected, int first, int second, bool enabled) noexcept {
    return enabled ? std::max(first, second) : selected;
}
double beta_parent_probability(double maternal_weight,double paternal_weight) {
    // AC460/AD2B0: invalid normalized weights use 1/2, rather than clipping
    // each weight or eliminating a parent with an empty skill pool.
    const double q=maternal_weight/(maternal_weight+paternal_weight);
    return std::isfinite(q)&&q>=0.&&q<=1.?q:.5;
}
double beta_stat_maternal_probability(int maternal,int paternal,const BetaInheritance& environment) {
    if (environment.prefer_higher_stats)
        return apply_prefer_higher_stat(maternal, maternal, paternal, true) == maternal ? 1. : 0.;
    double a=environment.parameters[6],b=environment.parameters[7];
    const double bias=environment.parameters[8];
    if(maternal>paternal) {if(bias>0.) a+=bias;else b-=bias;}
    if(paternal>maternal) {if(bias>0.) b+=bias;else a-=bias;}
    return beta_parent_probability(a,b);
}
double beta_new_disorder_attempt(double native_coi,const BetaInheritance& environment) {
    if(!std::isfinite(native_coi)||native_coi<0.||native_coi>1.) throw std::runtime_error("Invalid native COI");
    return environment.suppress_new_disorder?0.:.02+.4*std::clamp(native_coi-.2,0.,1.);
}
double beta_part_maternal_probability(bool maternal_definition,bool maternal_defect,
    bool paternal_definition,bool paternal_defect,double native_coi,const BetaInheritance& environment) {
    if(!std::isfinite(native_coi)||native_coi<0.||native_coi>1.) throw std::runtime_error("Invalid native COI");
    double a=1.,b=1.;
    const auto apply=[&](bool present,bool defect,double& own,double& other) {
        if(!present)return;
        const double bias=defect?2.*native_coi+environment.parameters[16]:environment.parameters[15];
        if(!std::isfinite(bias))throw std::runtime_error("Invalid native physical bias");
        if(bias>0.)own+=bias;else other-=bias;
    };
    apply(maternal_definition,maternal_defect,a,b);
    apply(paternal_definition,paternal_defect,b,a);
    return beta_parent_probability(a,b);
}
const std::string* beta_preferred_parental_skill(const std::vector<std::string>& first,
    const std::vector<std::string>& second, const std::set<std::string>& targets, bool passive) {
    const std::string* preferred = nullptr;
    for (const auto* parent : {&first, &second}) for (const auto& slot : *parent) {
        const auto found = targets.find(passive ? slot : beta_inherited_active_id(slot));
        if (found != targets.end() && (!preferred || *found < *preferred)) preferred = &*found;
    }
    return preferred;
}

std::string beta_skill_share_passive(const nlohmann::json& slots) {
    if (!slots.is_array() || slots.size() > 2) throw std::runtime_error("Invalid native passive slots");
    if (slots.size() != 2) return {};
    const auto id = [](const nlohmann::json& slot) {
        return slot.is_string() ? slot.get<std::string>() : slot.at("id").get<std::string>();
    };
    std::string forced;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const auto& slot = slots.at(i);
        if (id(slot) != "SkillShare") continue;
        if (slot.at("tier") != 2) continue;
        const auto other = id(slots.at(1-i));
        if (!other.empty() && other != "None") forced = other;
    }
    return forced;
}

std::map<std::string,double> beta_skill_draw(const std::vector<std::string>& maternal,
    const std::vector<std::string>& paternal,bool maternal_has_class,bool paternal_has_class,
    const BetaInheritance& environment,bool passive) {
    const unsigned index=passive?12:9;
    const double wm=environment.parameters[index],wd=environment.parameters[index+1];
    const double favor=std::clamp(environment.parameters[index+2],0.,1.);
    const double ordinary=beta_parent_probability(wm,wd);
    const double favored=maternal_has_class==paternal_has_class?ordinary:
        beta_parent_probability(maternal_has_class?wm:0.,paternal_has_class?wd:0.);
    const double q=(1.-favor)*ordinary+favor*favored;
    std::map<std::string,double> result;
    const auto add=[&](const std::vector<std::string>& slots,double weight) {
        std::vector<std::string> pool;
        for(const auto& id:slots) if(!id.empty()&&id!="None"&&(!passive||id!="SkillShare"))
            pool.push_back(passive?id:beta_inherited_active_id(id));
        if(pool.empty()) result[""]+=weight;
        else for(const auto& id:pool) result[id]+=weight/static_cast<double>(pool.size());
    };
    add(maternal,q);add(paternal,1.-q);
    if (environment.enhancements && environment.enhancements->prefer_target_skills) {
        const auto& targets = passive ? environment.enhancements->target_passive_ids : environment.enhancements->target_active_ids;
        if (const auto* preferred = beta_preferred_parental_skill(maternal, paternal, targets, passive)) {
            double replaceable = 0.;
            for (auto it = result.begin(); it != result.end();) {
                if (targets.contains(it->first)) { ++it; continue; }
                replaceable += it->second;
                it = result.erase(it);
            }
            result[*preferred] += replaceable;
        }
    }
    return result;
}
}
