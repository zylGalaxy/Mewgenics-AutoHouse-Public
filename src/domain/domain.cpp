#include "autohouse/domain.h"
#include <algorithm>
#include <cmath>
#include <climits>
#include <stdexcept>
#include <string_view>

namespace autohouse {
using nlohmann::json;
std::string beta_inherited_active_id(std::string id) {
    while(!id.empty()&&id.back()>='0'&&id.back()<='9')id.pop_back();
    return id;
}
namespace {
template<class T> std::optional<T> optional(const json& value, const char* key) {
    const auto it = value.find(key);
    return it == value.end() || it->is_null() ? std::nullopt : std::optional<T>(it->get<T>());
}
std::set<std::string> ids(const json& input) {
    if (!input.is_array()) throw std::runtime_error("Expected an ID array");
    std::set<std::string> result;
    for (const auto& value : input) {
        const auto id = value.is_string() ? value.get<std::string>() : value.at("id").get<std::string>();
        if (!id.empty() && id != "None") result.insert(id);
    }
    return result;
}
int slot_index(const std::string& name) {
    for (int i = 0; i < 10; ++i) if (name == slot_names[i]) return i;
    throw std::runtime_error("Unknown logical slot: " + name);
}
void read_targets(const json& object, std::array<std::set<std::string>, 10>& targets) {
    if (!object.is_object()) throw std::runtime_error("Expected logical-slot target object");
    for (auto it = object.begin(); it != object.end(); ++it) targets[slot_index(it.key())] = ids(it.value());
}
Sex read_sex(const std::string& value) {
    if(value=="male") return Sex::male;
    if(value=="female") return Sex::female;
    if(value=="neutral") return Sex::neutral;
    if(value=="unknown") return Sex::unknown;
    throw std::runtime_error("Unknown sex label");
}
unsigned quota(const json& e,const char* key,unsigned fallback) {
    if(e.contains(key)&&!e[key].is_number_integer()) throw std::runtime_error("Quota/capacity must be an integer");
    const auto value=e.value(key,static_cast<long long>(fallback));
    if(value<0||value>100000) throw std::runtime_error("Invalid quota/capacity");
    return static_cast<unsigned>(value);
}
double finite(double value) {
    if(!std::isfinite(value)) throw std::runtime_error("Expected a finite number");
    return value;
}
double probability(double value) {
    finite(value);
    if(value<0.||value>1.) throw std::runtime_error("Expected probability in [0,1]");
    return value;
}
}
double RuleSet::active_attempt_1(double s) const { return std::clamp(active_attempt_base[0] + active_attempt_slope[0] * finite(s), 0., 1.); }
double RuleSet::active_attempt_2(double s) const { return std::clamp(active_attempt_base[1] + active_attempt_slope[1] * finite(s), 0., 1.); }
double RuleSet::passive_attempt(double s) const { return std::clamp(passive_attempt_base + passive_attempt_slope * finite(s), 0., 1.); }
House house_from_json(const json& input) {
    House house;
    if(input.contains("house_record")&&input.at("house_record").is_object())
        house.squad_seen=input.at("house_record").value("squad_seen",false);
    house.source_kind = input.value("snapshot_kind", "unknown");
    house.save_id = optional<std::string>(input,"save_id").value_or("");
    if(input.contains("state_version")&&!input["state_version"].is_null()) {
        const auto& v=input["state_version"];
        if(!v.is_string()&&!v.is_number_integer()) throw std::runtime_error("Invalid state version");
        house.version=v.is_string()?v.get<std::string>():v.dump();
    }
    house.game_build_id = optional<std::string>(input,"game_build_id").value_or("");
    if(input.contains("source")) house.executable_sha256=input["source"].value("executable_sha256", "");
    house.native_pedigree_verified=input.value("pedigree_metadata",json::object()).value("coefficient_semantics_verified",false)
        && house.source_kind=="live_house" && !house.executable_sha256.empty();
    house.day = input.at("day").get<long long>();
    house.live = input.contains("source") && input["source"].value("live_memory", false);
    house.planning_ready = input.value("planning_ready", false);
    std::set<std::string> seen;
    static const std::map<std::string, int> physical{{"head",0},{"body",1},{"tail",2},{"mouth",3},{"fur",4},
        {"arm_left",5},{"arm_right",5},{"leg_left",6},{"leg_right",6},{"eye_left",7},{"eye_right",7},
        {"brow_left",8},{"brow_right",8},{"ear_left",9},{"ear_right",9}};
    for (const auto& entry : input.at("cats")) {
        Cat cat;
        cat.id = entry.at("id").get<std::string>();
        if (cat.id.empty() || !seen.insert(cat.id).second) throw std::runtime_error("Duplicate/empty cat ID");
        cat.name = entry.value("name", ""); cat.room_id = optional<std::string>(entry,"room_id").value_or("");
        if (entry.contains("alive")) cat.alive = optional<bool>(entry, "alive");
        else if (entry.contains("dead_flag")) cat.alive = !entry.at("dead_flag").get<bool>();
        cat.breeding_eligible = optional<bool>(entry, "breeding_eligible");
        cat.expedition_eligible = optional<bool>(entry, "expedition_eligible");
        cat.injured = optional<bool>(entry, "injured");
        cat.kitten = optional<bool>(entry, "is_kitten");
        cat.native_id64 = optional<std::string>(entry,"native_id64").value_or("");
        cat.in_adventure_box = optional<bool>(entry,"in_adventure_box").value_or(false);
        cat.managed = entry.value("location_kind","room")=="room" &&
            !(house.save_id=="steamcampaign03.sav"&&cat.room_id=="Floor1_Small");
        cat.disposal_blocked = entry.value("disposal_blocked",false);
        cat.locked = entry.value("locked", false) || entry.value("user_protected",false); cat.retired = entry.value("retired", false); cat.stray = entry.value("stray", false);
        if(entry.contains("evolution_hold"))cat.locked=cat.disposal_blocked=true;
        const auto sex = entry.value("sex", "unknown");
        cat.sex = read_sex(sex);
        cat.sex_code=optional<unsigned>(entry,"sex_code");
        cat.can_sire=optional<bool>(entry,"can_sire");cat.can_bear=optional<bool>(entry,"can_bear");
        if(entry.contains("attracted_to")&&!entry["attracted_to"].is_null()) {
            cat.attracted_to=std::set<Sex>{};
            for(const auto& value:entry["attracted_to"]) cat.attracted_to->insert(read_sex(value.get<std::string>()));
        }
        const auto type = entry.value("breeding_type", "unknown");
        cat.breeding_type = type == "ordinary" ? BreedingType::ordinary : type == "special" ? BreedingType::special : BreedingType::unknown;
        if(type!="ordinary"&&type!="special"&&type!="unknown") throw std::runtime_error("Unknown breeding type");
        cat.age = optional<int>(entry, "age_days");
        if (!cat.age && entry.contains("lifecycle") && entry["lifecycle"].is_object()) cat.age = optional<int>(entry["lifecycle"], "age_days");
        if(cat.age&&*cat.age<0) throw std::runtime_error("Negative cat age");
        if (entry.contains("personality") && entry["personality"].is_object()) {
            cat.libido = optional<double>(entry["personality"], "libido_raw");
            if(!cat.libido) cat.libido=optional<double>(entry["personality"],"libido");
            cat.fertility=optional<double>(entry["personality"],"fertility_raw");
            cat.sexuality_raw=optional<double>(entry["personality"],"sexuality_raw");
            cat.aggression = optional<double>(entry["personality"], "aggression");
        }
        if(entry.contains("fertility")) cat.fertility=optional<double>(entry,"fertility");
        if(entry.contains("relationships")&&entry["relationships"].is_object()) cat.aggression=optional<double>(entry["relationships"],"aggression_raw");
        for(const auto& v:{cat.fertility,cat.libido,cat.aggression,cat.sexuality_raw}) if(v) finite(*v);
        if (entry.contains("compatibility") && entry["compatibility"].is_object()) {
            cat.compatibility = entry["compatibility"].get<std::map<std::string,double>>();
            for (const auto& [id, score] : cat.compatibility) finite(score);
        }
        if (entry.contains("physical_parts")) {
            std::set<std::string> physical_seen;
            cat.physical_parts=entry["physical_parts"];
            for(const auto& part:entry["physical_parts"]) {
                const auto slot=part.at("slot").get<std::string>();
                if(!physical_seen.insert(slot).second) throw std::runtime_error("Duplicate physical slot");
                const int i=physical.at(slot);
                const auto id=std::string(slot_names[i])+":"+std::to_string(part.at("part_id").get<unsigned>());
                const double weight=i<5?1.:.5;
                cat.parts[i][id]+=weight;
                if(part.contains("birth_defect")&&part["birth_defect"].is_boolean()) cat.defect_known_mass[i]+=weight;
                if(part.contains("birth_defect")&&part["birth_defect"]==true) cat.defect_parts[i][id]+=weight;
            }
        }
        if (entry.contains("base_stats")) {
            if (entry["base_stats"].size() != 7) throw std::runtime_error("Expected seven base stats");
            for (int i=0;i<7;++i) if (!entry["base_stats"][i].is_null()) cat.base_stats[i] = entry["base_stats"][i].get<int>();
        }
        cat.skills_known=entry.contains("active_skill_slots")&&!entry["active_skill_slots"].is_null();
        cat.passives_known=entry.contains("passive_slots")&&!entry["passive_slots"].is_null();
        cat.disorders_known=entry.contains("disorder_slots")&&!entry["disorder_slots"].is_null();
        if(cat.skills_known) {
            cat.displayed_skills=ids(entry["active_skill_slots"]);
            for(const auto& id:cat.displayed_skills) {
                auto inherited=beta_inherited_active_id(id);
                if(inherited.empty())cat.skills_known=false;
                else cat.skills.insert(inherited);
            }
        }
        if(cat.passives_known) {
            cat.displayed_passives=ids(entry["passive_slots"]);
            cat.passives=cat.displayed_passives;
            cat.passives.erase("SkillShare");
        }
        if(entry.contains("catalog"))for(const auto* key:{"active_skill_slots","passive_slots"})
            if(entry.at("catalog").contains(key))for(const auto& ref:entry.at("catalog").at(key))
                if(ref.value("status","")=="unresolved") {
                    if(std::string_view(key)=="active_skill_slots")cat.skills_known=false;
                    else cat.passives_known=false;
                }
        if(cat.disorders_known) cat.disorders=ids(entry["disorder_slots"]);
        house.cats.push_back(std::move(cat));
    }
    for (const auto& e : input.contains("pedigree")&&!input["pedigree"].is_null()?input["pedigree"]:json::array()) {
        house.pedigree.push_back({e.at("id").get<std::string>(), optional<std::string>(e,"parent_a"),
            optional<std::string>(e,"parent_b"), e.value("confirmed_founder",false), optional<double>(e,"own_coi"),
            house.native_pedigree_verified?optional<double>(e,"native_inbreeding_coefficient"):std::nullopt});
    }
    if (input.contains("furniture") && !input["furniture"].is_null()) {
        if (!input["furniture"].is_array()) throw std::runtime_error("Expected a furniture array");
        for (const auto& item : input["furniture"]) {
            if (item.value("type_id", "") != "poop") continue;
            const auto id = item.at("instance_id").get<std::string>();
            const bool locked = item.contains("locked") && item.at("locked").is_boolean()
                ? item.at("locked").get<bool>() : true;
            if (id.empty() || !house.poop_pickups.emplace(id, PoopPickup{
                    optional<std::string>(item, "room_id").value_or(""), locked}).second)
                throw std::runtime_error("Duplicate/empty poop pickup instance ID");
        }
    }
    return house;
}
Policy policy_from_json(const json& input) {
    Policy policy;
    const auto selection = input.value("selection", json::object());
    policy.all7 = selection.value("all7", false);
    policy.protect_all7_routes=policy.all7&&selection.value("protect_all7_routes",false);
    policy.plan_all7_routes=policy.all7&&selection.value("plan_all7_routes",false);
    policy.outcross_all7=policy.plan_all7_routes&&policy.protect_all7_routes&&selection.value("outcross_all7",false);
    policy.dual_all7=policy.outcross_all7&&selection.value("dual_all7",false);
    if(policy.dual_all7&&selection.contains("lineage_target")){
        const auto& value=selection.at("lineage_target");
        if(!value.is_number_integer()||value<0||value>512||(value!=0&&value<4))
            throw std::runtime_error("Lineage target must be zero or 4..512");
        policy.lineage_target=value.get<int>();
        policy.squad_first=policy.lineage_target>0&&selection.value("squad_first",false);
        policy.sustain_squad=policy.squad_first&&selection.value("sustain_squad",false);
    }
    policy.simplify_breeding_types = selection.value("simplify_breeding_types", true);
    policy.discard_nonstandard_breeding = selection.value("discard_nonstandard_breeding", true);
    policy.discard_redundant_live = selection.value("discard_redundant_live", false);
    policy.asset_library_initialized = input.value("asset_library_initialized", false);
    policy.protected_ids = ids(input.value("protected_ids", json::array()));
    policy.valuable_skills = ids(input.value("valuable_skills", json::array()));
    policy.valuable_passives = ids(input.value("valuable_passives", json::array()));
    read_targets(input.value("valuable_parts", json::object()), policy.valuable_parts);
    std::set<std::string> profile_ids;
    for (const auto& e : input.value("profiles", json::array())) {
        Profile p; p.id = e.at("id").get<std::string>();
        if (p.id.empty() || !profile_ids.insert(p.id).second) throw std::runtime_error("Duplicate/empty Profile ID");
        read_targets(e.value("allowed", json::object()), p.allowed);
        p.skills = ids(e.value("skills", json::array())); p.passives = ids(e.value("passives", json::array()));
        p.minimum_carriers = quota(e,"minimum_carriers",2); p.minimum_breeders = quota(e,"minimum_breeders",2);
        p.minimum_young = quota(e,"minimum_young",2); p.young_max_age = e.value("young_max_age", 7);
        if(p.young_max_age<0) throw std::runtime_error("Negative young age threshold");
        policy.profiles.push_back(std::move(p));
    }
    return policy;
}
RuleSet rules_from_json(const json& input) {
    RuleSet rules; rules.game_build_id = input.at("game_build_id").get<std::string>();
    if(rules.game_build_id.empty()) throw std::runtime_error("RuleSet requires build ID");
    rules.executable_sha256=input.value("executable_sha256", "");rules.status=input.value("status",rules.status);
    rules.birth_reset_probability = input.value("birth_reset_probability", .2);
    rules.parent_a_probability = input.value("parent_a_probability", .5);
    if (!std::isfinite(rules.birth_reset_probability) || rules.birth_reset_probability < 0 || rules.birth_reset_probability > 1 ||
        !std::isfinite(rules.parent_a_probability) || rules.parent_a_probability < 0 || rules.parent_a_probability > 1)
        throw std::runtime_error("Invalid RuleSet probabilities");
    const auto enhancements = input.value("enhancements", json::object());
    rules.prefer_higher_stats = enhancements.value("prefer_higher_stats", false);
    rules.protect_parental_target_mutations = enhancements.value("protect_parental_target_mutations", false);
    rules.prefer_target_skills = enhancements.value("prefer_target_skills", false);
    const auto skill_targets = [&](const char* key) {
        const auto values = enhancements.value(key, json::array());
        if (!values.is_array() || values.size() > 256) throw std::runtime_error("Invalid target skill list");
        std::set<std::string> result;
        for (const auto& value : values) {
            const auto id = value.get<std::string>();
            if (id.empty() || id.size() > 256 || id.find('\0') != std::string::npos || id == "None" ||
                (std::string_view(key) == "target_passive_ids" && id == "SkillShare") ||
                (std::string_view(key) == "target_active_ids" && id.back() >= '0' && id.back() <= '9') ||
                !result.insert(id).second)
                throw std::runtime_error("Invalid or duplicate inherited target skill ID");
        }
        return result;
    };
    rules.target_active_ids = skill_targets("target_active_ids");
    rules.target_passive_ids = skill_targets("target_passive_ids");
    if (rules.prefer_target_skills && rules.target_active_ids.empty() && rules.target_passive_ids.empty())
        throw std::runtime_error("Target skill enhancement requires at least one inherited ID");
    const auto mutation_targets = enhancements.value("target_mutation_ids", json::object());
    if (!mutation_targets.is_object()) throw std::runtime_error("Expected a target mutation object by logical slot");
    for (auto slot = mutation_targets.begin(); slot != mutation_targets.end(); ++slot) {
        auto& targets = rules.target_mutation_ids.at(slot_index(slot.key()));
        if (!slot->is_array() || slot->empty() || slot->size() > 128)
            throw std::runtime_error("Invalid target mutation list by logical slot");
        for (const auto& id : *slot) {
            if (!id.is_number_integer() || id.get<std::uint64_t>() > UINT32_MAX ||
                !targets.insert(id.get<std::uint32_t>()).second)
                throw std::runtime_error("Target mutation IDs must be unique unsigned 32-bit game IDs");
        }
    }
    if (rules.protect_parental_target_mutations && mutation_targets.empty())
        throw std::runtime_error("Mutation protection requires at least one parental target ID");
    const auto skills=input.value("skills",json::object());
    rules.active_attempt_base=skills.value("active_base",rules.active_attempt_base);
    rules.active_attempt_slope=skills.value("active_slope",rules.active_attempt_slope);
    rules.passive_attempt_base=probability(skills.value("passive_base",rules.passive_attempt_base));
    rules.passive_attempt_slope=finite(skills.value("passive_slope",rules.passive_attempt_slope));
    for(const auto p:rules.active_attempt_base) probability(p);
    for(const auto p:rules.active_attempt_slope) finite(p);
    rules.active_capacity=quota(skills,"active_capacity",4);rules.passive_capacity=quota(skills,"passive_capacity",2);
    const auto disorders=input.value("disorders",json::object());
    rules.disorder_inherit_attempt=probability(disorders.value("parent_attempt",.15));
    rules.disorder_floor=probability(disorders.value("new_floor",.02));
    rules.disorder_coi_slope=finite(disorders.value("coi_slope",.4));
    rules.disorder_offset=finite(disorders.value("offset",-.06));
    if(input.contains("stat_delta_pool")) {
        rules.stat_delta_pool.clear();double sum=0.;
        for(auto it=input["stat_delta_pool"].begin();it!=input["stat_delta_pool"].end();++it) {
            std::size_t used=0;const int delta=std::stoi(it.key(),&used);
            if(used!=it.key().size()) throw std::runtime_error("Invalid stat delta");
            const double p=finite(it.value().get<double>());
            if(p<0.) throw std::runtime_error("Negative stat weight");
            rules.stat_delta_pool[delta]=p;sum+=p;
        }
        if(!std::isfinite(sum)||sum<=0.) throw std::runtime_error("Empty/invalid stat pool");
        for(auto& [delta,p]:rules.stat_delta_pool) p/=sum;
    }
    const auto codes=input.value("sex_codes",json::object());
    for(auto it=codes.begin();it!=codes.end();++it) {
        std::size_t used=0;auto code=std::stoul(it.key(),&used);
        if(used!=it.key().size()||code>UINT_MAX) throw std::runtime_error("Invalid sex code");
        rules.sex_codes[static_cast<unsigned>(code)]=read_sex(it.value().get<std::string>());
    }
    for (const auto* field : {"reset_pools", "part_selection_weights"}) {
        const auto object = input.value(field, json::object());
        for (auto it = object.begin(); it != object.end(); ++it) {
            auto values = it.value().get<PartDistribution>();
            double total = 0.;
            for (const auto& [id,p] : values) {
                if (id.empty() || !std::isfinite(p) || p < 0) throw std::runtime_error("Invalid part probability/weight");
                total += p;
            }
            if(!std::isfinite(total)) throw std::runtime_error("Overflow in part pool");
            if (std::string(field) == "reset_pools") {
                if (total <= 0.) throw std::runtime_error("Empty reset pool");
                for (auto& [id,p] : values) p /= total;
                rules.reset_pools[slot_index(it.key())] = std::move(values);
            } else rules.part_selection_weights[slot_index(it.key())] = std::move(values);
        }
    }
    return rules;
}
void apply_rules(House& house,const RuleSet& rules) {
    if(house.game_build_id.empty()||house.game_build_id!=rules.game_build_id) throw std::runtime_error("Snapshot and RuleSet build mismatch/missing");
    if(!house.executable_sha256.empty() && (rules.executable_sha256.empty()||house.executable_sha256!=rules.executable_sha256))
        throw std::runtime_error("Snapshot and RuleSet executable fingerprint mismatch/missing");
    for(auto& cat:house.cats) if(cat.sex==Sex::unknown&&cat.sex_code&&rules.sex_codes.contains(*cat.sex_code)) cat.sex=rules.sex_codes.at(*cat.sex_code);
}
Profile profile_from_cat(const Cat& cat, std::string id) {
    Profile result; result.id = std::move(id);
    for (int i=0;i<10;++i) for (const auto& [part,p] : cat.parts[i]) if (p > 0) result.allowed[i].insert(part);
    return result;
}
json profile_to_json(const Profile& profile) {
    json allowed=json::object();
    for(int i=0;i<10;++i) if(!profile.allowed[i].empty()) allowed[slot_names[i]]=profile.allowed[i];
    return {{"id",profile.id},{"allowed",allowed},{"skills",profile.skills},{"passives",profile.passives},
        {"minimum_carriers",profile.minimum_carriers},{"minimum_breeders",profile.minimum_breeders},
        {"minimum_young",profile.minimum_young},{"young_max_age",profile.young_max_age}};
}
}
