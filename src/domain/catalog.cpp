#include "autohouse/catalog.h"
#include "autohouse/beta_target.h"
#include <fstream>
#include <map>
#include <cmath>
#include <stdexcept>
#include <bit>

namespace autohouse {
using nlohmann::json;
Catalog::Catalog(json data) : data_(std::move(data)) {
    if (data_.at("schema_version") != 1 || !data_.at("categories").is_object() ||
        !data_.at("catalog_version").is_string() || data_.at("catalog_version").get<std::string>().empty() ||
        !data_.at("game_build_id").is_string() || data_.at("game_build_id").get<std::string>().empty())
        throw std::runtime_error("Unsupported catalog schema");
    for (const auto& group : data_.at("categories")) {
        if (!group.is_object()) throw std::runtime_error("Catalog category must be an object");
        for (auto entry = group.begin(); entry != group.end(); ++entry) {
            const auto& value = entry.value();
            if (!value.is_object() || value.at("id") != entry.key() || !value.at("source").is_string())
                throw std::runtime_error("Invalid catalog entry identity/source");
            for (const auto* field : {"name", "description"}) {
                const auto& text = value.at(field);
                if (!text.is_object() || !text.at("key").is_string() || !text.at("en").is_string() ||
                    !text.at("zh-cn").is_string()) throw std::runtime_error("Invalid catalog localization");
            }
        }
    }
}
Catalog Catalog::load(const std::filesystem::path& path) {
    std::ifstream stream(path);
    if (!stream) throw std::runtime_error("Cannot open catalog");
    return Catalog(json::parse(stream));
}
const json* Catalog::find(std::string_view category, std::string_view id) const {
    const auto& groups = data_.at("categories");
    const auto group = groups.find(std::string(category));
    if (group == groups.end()) return nullptr;
    const auto entry = group->find(std::string(id));
    return entry == group->end() ? nullptr : &*entry;
}
json Catalog::describe(std::string_view category, std::string_view id, unsigned tier) const {
    if (id.empty() || id == "None") return {{"id", id}, {"status", "empty"}};
    const auto* entry = find(category, id);
    if (!entry) {
        json result{{"id", id}, {"status", "unresolved"}};
        if (category == "rooms" && data_.at("categories").contains("rooms")) {
            json candidates = json::array();
            for (const auto& room : data_.at("categories").at("rooms"))
                if (room.value("saved_room_id", "") == id) candidates.push_back(room.at("id"));
            if (!candidates.empty()) result["candidate_definition_ids"] = std::move(candidates);
        }
        return result;
    }
    json result = {{"id", id}, {"status", "resolved"}, {"name", entry->at("name")},
        {"description", entry->at("description")}, {"source", entry->at("source")}};
    if (tier) {
        result["tier_status"] = "unresolved";
        if (entry->contains("tiers")) {
            const auto it = (*entry)["tiers"].find(std::to_string(tier));
            if (it != (*entry)["tiers"].end()) {
                result["description"] = it->at("description");
                result["tier_status"] = "resolved";
            }
        }
        result["tier"] = tier;
    }
    for (const auto* field : {"references", "class_id", "declared_attributes", "declared_geometry", "geometry", "tags", "birth_defect"})
        if (entry->contains(field)) result[field] = entry->at(field);
    return result;
}
static void annotate_house(json& snapshot, const Catalog& catalog, bool live) {
    if (snapshot.value("snapshot_kind", "") != (live ? "live_house_partial" : "saved_house_partial") ||
        snapshot.at("complete") != false || snapshot.at("planning_ready") != false ||
        snapshot.at("source").at("live_memory") != live)
        throw std::runtime_error("Catalog annotation requires a matching partial snapshot source");
    const auto build = snapshot.find("game_build_id");
    if (build != snapshot.end() && !build->is_null() && *build != catalog.data().at("game_build_id"))
        throw std::runtime_error("Snapshot and catalog game builds differ");
    static const std::map<std::string, std::string> slots{
        {"fur", "texture"}, {"body", "body"}, {"head", "head"}, {"tail", "tail"}, {"mouth", "mouth"},
        {"leg_left", "legs"}, {"leg_right", "legs"}, {"arm_left", "arms"}, {"arm_right", "arms"},
        {"eye_left", "eyes"}, {"eye_right", "eyes"}, {"brow_left", "eyebrows"}, {"brow_right", "eyebrows"},
        {"ear_left", "ears"}, {"ear_right", "ears"}};
    json counts = {{"resolved", 0}, {"unresolved", 0}, {"empty", 0}};
    auto lookup = [&](const std::string& group, const std::string& id, unsigned tier = 0) {
        auto value = catalog.describe(group, id, tier);
        const auto status = value["status"].get<std::string>();
        counts[status] = counts[status].get<unsigned>() + 1;
        return value;
    };
    for (auto& cat : snapshot.at("cats")) {
        json info = {{"physical_parts", json::array()}, {"active_skill_slots", json::array()},
            {"passive_slots", json::array()}, {"disorder_slots", json::array()}};
        for (const auto& part : cat.at("physical_parts")) {
            const auto slot = part.at("slot").get<std::string>();
            const auto raw=part.at("part_id").get<std::uint32_t>();
            const auto logical=slots.at(slot)+":"+std::to_string(raw);
            auto resource=logical;
            const bool beta=!beta_executable_sha256(catalog.data().at("game_build_id").get_ref<const std::string&>()).empty();
            if(beta) {
                // 74DAB0 maps native arm kinds 13/14 to the legs resource.
                // 7D5E30/51DE0 format the raw lookup index as signed i32.
                const auto prefix=slot=="arm_left"||slot=="arm_right"?"legs":slots.at(slot);
                const auto index=part.value("lookup_part_id",raw);
                resource=prefix+":"+std::to_string(std::bit_cast<std::int32_t>(index));
            }
            auto value = lookup("mutations",resource);
            if(beta) {value["resource_id"]=resource;value["id"]=logical;}
            value["physical_slot"] = slot;
            value["effect_definition_present"] = value.at("status") == "resolved";
            if (value.at("status") == "unresolved") {
                value["tags"] = json::array();
                value["birth_defect"] = nullptr;
                value["classification_source"] = "unresolved static metadata; live physical_parts contains the native predicate result";
            }
            info["physical_parts"].push_back(std::move(value));
        }
        for (const auto& id : cat.at("active_skill_slots"))
            info["active_skill_slots"].push_back(lookup("abilities", id.get<std::string>()));
        for (const auto& [field, group] : {std::pair{"passive_slots", "passives"}, {"disorder_slots", "disorders"}})
            for (const auto& value : cat.at(field))
                info[field].push_back(lookup(group, value.at("id").get<std::string>(), value.at("tier").get<unsigned>()));
        cat["catalog"] = std::move(info);
        if (live) {
            cat["birth_defects"] = json::array();
            for (const auto& part : cat.at("physical_parts"))
                if (part.value("birth_defect", false)) cat["birth_defects"].push_back({{"slot", part.at("slot")}, {"part_id", part.at("part_id")}});
        }
    }
    for (auto& item : snapshot.at("furniture")) {
        const auto id = item.at("type_id").get<std::string>();
        item["catalog"] = lookup("furniture", id);
        if (live) if (const auto* entry = catalog.find("furniture", id)) {
            if (item.at("placement_rules").is_null()) item["placement_rules"] = entry->value("geometry", json(nullptr));
            else if (entry->contains("geometry")) {
                item["placement_rules"]["catalog_source"] = entry->at("geometry").value("source", "");
                item["placement_rules"]["cell_sample_offset"] = entry->at("geometry").value("cell_sample_offset", json{0.5, 0.5});
            }
            item["attributes"] = {{"Comfort", 0.0}, {"Appeal", 0.0}, {"Health", 0.0}, {"Stimulation", 0.0},
                {"Mutation", 0.0}, {"Evolution", 0.0}, {"FoodStorage", 0.0}};
            const auto multiplier = (item.at("record_flags_raw").get<std::uint64_t>() & 2) ? 2.0 : 1.0;
            item["native_effect_multiplier"] = multiplier;
            item["special_effects"] = json::array();
            item["special_effect_definitions"] = entry->at("definition");
            for (const auto& effect : entry->at("definition").at("entries")) {
                const auto key = effect.at("key").get<std::string>();
                const auto unknown_attribute = [&] { if (item["attributes"].contains(key)) item["attributes"][key] = nullptr; };
                if (!effect.at("value").is_string()) { unknown_attribute(); continue; }
                const auto token = effect.at("value").get<std::string>();
                // Most definition strings are names, animation IDs or set IDs.
                // Reject those without raising/catching thousands of C++
                // conversion exceptions in the game's exception logger.
                if (token.empty() || token.find_first_not_of("0123456789+-.eE") != std::string::npos ||
                    token.find_first_of("0123456789") == std::string::npos) { unknown_attribute(); continue; }
                std::size_t consumed{};
                double value{};
                try { value = std::stod(token, &consumed); } catch (const std::exception&) { unknown_attribute(); continue; }
                if (consumed != token.size() || !std::isfinite(value)) { unknown_attribute(); continue; }
                if (item["attributes"].contains(key)) {
                    if (!item["attributes"][key].is_null()) item["attributes"][key] = item["attributes"][key].get<double>() + value * multiplier;
                }
                else item["special_effects"].push_back({{"id", key}, {"value", value * multiplier}});
            }
            item["effects_source"] = "catalog numeric declarations times native instance multiplier; room set bonuses are separate";
        }
    }
    if (live && catalog.data().at("categories").contains("injuries")) {
        std::map<unsigned, const json*> injuries;
        for (const auto& entry : catalog.data().at("categories").at("injuries")) {
            const auto index = entry.at("native_index").get<int>();
            if (index >= 0 && index < 16) injuries.emplace(static_cast<unsigned>(index), &entry);
        }
        for (auto& cat : snapshot.at("cats")) {
            cat["injuries"] = json::array();
            for (unsigned i = 0; i < 16; ++i) if (cat.at("injury_counts")[i] != 0) {
                const auto entry = injuries.find(i);
                cat["injuries"].push_back({{"native_index", i}, {"count", cat.at("injury_counts")[i]},
                    {"metadata", entry == injuries.end() ? json(nullptr) : catalog.describe("injuries", entry->second->at("id").get<std::string>())}});
            }
        }
    }
    for (auto& room : snapshot.at("rooms")) {
        room["catalog"] = lookup("rooms", room.at("id").get<std::string>());
        if (live && room["catalog"].contains("candidate_definition_ids")) {
            json matches = json::array();
            for (const auto& id : room["catalog"]["candidate_definition_ids"]) {
                auto entry = catalog.describe("rooms", id.get<std::string>());
                const auto& geometry = entry.at("declared_geometry");
                if (geometry.contains("width") && geometry.contains("height") &&
                    std::stoul(geometry.at("width").get<std::string>()) + 2 == room.at("geometry").at("grid_width") &&
                    std::stoul(geometry.at("height").get<std::string>()) + 2 == room.at("geometry").at("grid_height")) matches.push_back(entry);
            }
            if (matches.size() == 1) {
                room["catalog"] = matches.front();
                counts["unresolved"] = counts["unresolved"].get<unsigned>() - 1;
                counts["resolved"] = counts["resolved"].get<unsigned>() + 1;
            }
        }
    }
    snapshot["catalog_annotation"] = {{"catalog_version", catalog.data().at("catalog_version")},
        {"game_build_id", catalog.data().at("game_build_id")},
        {"save_build_verified", live}, {"counts", counts}, {"kind", "static_metadata_only"}};
}
void annotate_saved_house(json& snapshot, const Catalog& catalog) { annotate_house(snapshot, catalog, false); }
void annotate_live_house(json& snapshot, const Catalog& catalog) { annotate_house(snapshot, catalog, true); }
}
