#include "autohouse/snapshot.h"
#include <fstream>
#include <set>
#include <stdexcept>

namespace autohouse {
using nlohmann::json;
json missing_live_house_fields(const json& snapshot) {
    std::set<std::string> missing;
    const auto require = [&](const json& object, const char* field, const std::string& prefix) {
        if (!object.contains(field) || object.at(field).is_null()) missing.insert(prefix + field);
    };
    for (const auto* field : {"save_id", "day", "food", "food_capacity", "global_appeal", "catalog_annotation",
        "cats", "rooms", "furniture", "stray_cat_ids", "inventory_furniture_instance_ids", "pedigree"}) require(snapshot, field, "house.");
    for (const auto& cat : snapshot.at("cats")) {
        for (const auto* field : {"id", "name", "sex_code", "sex_presentation_code", "alive", "retired", "is_kitten", "breeding_eligible",
            "expedition_eligible", "base_stats", "effective_stats", "physical_parts", "injury_counts", "active_skill_slots",
            "passive_slots", "disorder_slots", "equipment_slots", "parents", "personality", "relationships", "user_protected"}) require(cat, field, "cat.");
        if (!cat.contains("room_id")) missing.insert("cat.room_id"); // Outside is explicitly null.
        if (!cat.contains("lifecycle") || cat.at("lifecycle").value("age_days", -1LL) < 0) missing.insert("cat.age_days");
        if (cat.value("base_stats", json::array()).size() != 7 || cat.value("effective_stats", json::array()).size() != 7) missing.insert("cat.stats");
        if (cat.value("physical_parts", json::array()).size() != 15) missing.insert("cat.physical_parts");
        for (const auto& part : cat.at("physical_parts")) if (!part.contains("birth_defect") || !part.at("birth_defect").is_boolean()) missing.insert("cat.birth_defect");
        if (cat.value("injury_counts", json::array()).size() != 16) missing.insert("cat.injury_counts");
        for (const auto* field : {"libido_raw", "sexuality_raw", "fertility_raw"}) require(cat.at("personality"), field, "cat.personality.");
        for (const auto* field : {"lover_id_raw", "love_raw", "enemy_id_raw", "hate_raw", "aggression_raw"}) require(cat.at("relationships"), field, "cat.relationships.");
    }
    const auto attributes = [&](const json& object, const char* field, const std::string& prefix) {
        if (!object.contains(field) || !object.at(field).is_object()) { missing.insert(prefix + field); return; }
        for (const auto* key : {"Comfort", "Appeal", "Health", "Stimulation", "Mutation", "Evolution", "FoodStorage"})
            if (!object.at(field).contains(key) || !object.at(field).at(key).is_number()) missing.insert(prefix + field + "." + key);
    };
    for (const auto& room : snapshot.at("rooms")) {
        attributes(room, "base_attributes", "room."); attributes(room, "effective_attributes", "room.");
        for (const auto* field : {"geometry", "resident_count", "comfort_population_penalty_applied", "cat_ids", "furniture_instance_ids", "catalog"}) require(room, field, "room.");
        if (room.value("catalog", json::object()).value("status", "") != "resolved") missing.insert("room.catalog_geometry");
        if (room.contains("cat_ids") && room.at("cat_ids").size() != room.at("resident_count")) missing.insert("room.population_consistency");
    }
    for (const auto& item : snapshot.at("furniture")) {
        attributes(item, "attributes", "furniture.");
        for (const auto* field : {"instance_id", "type_id", "room_id", "live_position_xy", "placement_rules", "special_effects", "locked"}) require(item, field, "furniture.");
    }
    if (snapshot.contains("catalog_annotation") && !snapshot.at("catalog_annotation").is_null()) require(snapshot.at("catalog_annotation"), "catalog_version", "catalog.");
    return json(missing);
}
json summarize_house_snapshot(const json& snapshot) {
    const auto kind = snapshot.at("snapshot_kind").get<std::string>();
    const bool live = kind == "live_house_partial" || kind == "live_house";
    if (snapshot.at("schema_version") != 1 || (!live && kind != "saved_house_partial") ||
        snapshot.at("source").at("live_memory") != live)
        throw std::runtime_error("Unsupported snapshot kind/schema/source");
    for (const auto* field : {"cats", "rooms", "furniture", "missing_fields"})
        if (!snapshot.at(field).is_array()) throw std::runtime_error("Snapshot collection is not an array");
    const auto unique_ids = [](const json& rows, const char* key) {
        std::set<std::string> result;
        for (const auto& row : rows) {
            const auto id = row.at(key).get<std::string>();
            if (id.empty() || !result.insert(id).second) throw std::runtime_error("Empty or duplicate snapshot identity");
        }
        return result;
    };
    const auto cats = unique_ids(snapshot.at("cats"), "id");
    const auto furniture = unique_ids(snapshot.at("furniture"), "instance_id");
    auto locations = unique_ids(snapshot.at("rooms"), "id");
    if (snapshot.contains("auxiliary_locations")) for (const auto& row : snapshot.at("auxiliary_locations")) locations.insert(row.at("id").get<std::string>());
    // Saved observations can contain auxiliary locations not exported as rooms.
    if (!live) { locations.insert("AdventureBox"); locations.insert("HousePipe"); }
    for (const auto& cat : snapshot.at("cats")) {
        if (cat.contains("room_id") && !cat.at("room_id").is_null()) {
            const auto id = cat.at("room_id").get<std::string>();
            if (!id.empty() && !locations.contains(id)) throw std::runtime_error("Cat references an absent location");
        }
        if (live && (cat.at("physical_parts").size() != 15 || cat.at("base_stats").size() != 7 || cat.at("effective_stats").size() != 7))
            throw std::runtime_error("Live cat parts/stats are incomplete");
    }
    for (const auto& room : snapshot.at("rooms")) {
        if (room.contains("cat_ids")) for (const auto& id : room.at("cat_ids"))
            if (!cats.contains(id.get<std::string>())) throw std::runtime_error("Room references an absent cat");
        if (room.contains("furniture_instance_ids")) for (const auto& id : room.at("furniture_instance_ids"))
            if (!furniture.contains(id.get<std::string>())) throw std::runtime_error("Room references absent furniture");
    }
    if (snapshot.at("complete") == true && live && !missing_live_house_fields(snapshot).empty())
        throw std::runtime_error("Complete snapshot has missing required M0 fields");
    json result = {{"snapshot_kind", kind}, {"live_memory_source", live}, {"complete", snapshot.at("complete")},
        {"planning_ready", snapshot.at("planning_ready")}, {"day", snapshot.at("day")},
        {"cat_count", cats.size()}, {"room_count", snapshot.at("rooms").size()}, {"furniture_count", furniture.size()},
        {"missing_fields", snapshot.at("missing_fields")}, {"imported_as", "offline_observation"}};
    if (live) result["m0_missing_fields"] = missing_live_house_fields(snapshot);
    return result;
}
json load_house_snapshot(const std::filesystem::path& path) {
    if (std::filesystem::file_size(path) > 64 * 1024 * 1024) throw std::runtime_error("Snapshot exceeds 64 MiB import limit");
    std::ifstream stream(path, std::ios::binary);
    if (!stream) throw std::runtime_error("Cannot open snapshot");
    auto snapshot = json::parse(stream);
    summarize_house_snapshot(snapshot);
    return snapshot;
}
}
