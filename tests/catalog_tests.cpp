#include "autohouse/catalog.h"
#include <iostream>
#include <stdexcept>

using nlohmann::json;
namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
template<class F> void rejects(F f, const char* message) {
    bool rejected = false;
    try { f(); } catch (const std::exception&) { rejected = true; }
    check(rejected, message);
}
json entry(const std::string& id) {
    const json text{{"key", "N"}, {"en", "English"}, {"zh-cn", "中文"}};
    return {{"id", id}, {"name", text}, {"description", text}, {"source", "data/test.gon"}};
}
json catalog_data() {
    auto passive = entry("P");
    passive["tiers"]["2"]["description"] = {{"key", "T"}, {"en", "Tier two"}, {"zh-cn", "二级"}};
    auto small = entry("SmallAttic"), large = entry("LargeAttic");
    small["saved_room_id"] = "Attic"; large["saved_room_id"] = "Attic";
    return {{"schema_version", 1}, {"catalog_version", "test:digest"}, {"game_build_id", "test"},
        {"categories", {{"abilities", {{"Skill", entry("Skill")}}}, {"passives", {{"P", passive}}},
            {"rooms", {{"KnownRoom", entry("KnownRoom")}, {"SmallAttic", small}, {"LargeAttic", large}}},
            {"mutations", {{"head:300", entry("head:300")}}}, {"furniture", {{"Chair", entry("Chair")}}}}}};
}
json saved_house() {
    return {{"snapshot_kind", "saved_house_partial"}, {"complete", false}, {"planning_ready", false},
        {"source", {{"live_memory", false}}}, {"missing_fields", {"personality", "pedigree"}},
        {"cats", {{{"id", "42"}, {"parents", nullptr}, {"effective_stats", nullptr},
            {"physical_parts", {{{"slot", "head"}, {"part_id", 300}}, {{"slot", "arm_left"}, {"part_id", 0}}}},
            {"active_skill_slots", {"Skill", "Unknown", "None"}},
            {"passive_slots", {{{"id", "P"}, {"tier", 2}}}}, {"disorder_slots", json::array()}}}},
        {"furniture", {{{"type_id", "Chair"}}}},
        {"rooms", {{{"id", "KnownRoom"}, {"geometry", nullptr}}, {{"id", "Attic"}, {"geometry", nullptr}}}}};
}
}
int main() {
    try {
        const autohouse::Catalog catalog(catalog_data());
        auto saved = saved_house();
        const auto original = saved;
        autohouse::annotate_saved_house(saved, catalog);
        check(saved["cats"][0]["catalog"]["passive_slots"][0]["description"]["zh-cn"] == "二级", "Tier localization");
        check(saved["catalog_annotation"]["counts"] == json{{"resolved", 5}, {"unresolved", 3}, {"empty", 1}}, "Honest coverage counts");
        check(saved["rooms"][1]["catalog"]["candidate_definition_ids"].size() == 2, "Ambiguous Attic not guessed");
        check(saved["catalog_annotation"]["save_build_verified"] == false, "Saved build remains unverified");
        saved.erase("catalog_annotation");
        for (auto& cat : saved["cats"]) cat.erase("catalog");
        for (auto& item : saved["furniture"]) item.erase("catalog");
        for (auto& room : saved["rooms"]) room.erase("catalog");
        check(saved == original, "Static annotations must preserve every saved field and capability");
        check(catalog.describe("passives", "P", 99)["tier_status"] == "unresolved", "Unknown tier remains unknown");
        auto mismatch = saved_house(); mismatch["game_build_id"] = "different";
        rejects([&] { autohouse::annotate_saved_house(mismatch, catalog); }, "Build mismatch rejected");
        auto live = saved_house(); live["source"]["live_memory"] = true;
        rejects([&] { autohouse::annotate_saved_house(live, catalog); }, "Live snapshot rejected");
        auto runtime_data = catalog_data();
        runtime_data["categories"]["rooms"]["SmallAttic"]["declared_geometry"] = {{"width", "16"}, {"height", "7"}};
        runtime_data["categories"]["rooms"]["LargeAttic"]["declared_geometry"] = {{"width", "35"}, {"height", "9"}};
        runtime_data["categories"]["furniture"]["Chair"]["definition"]["entries"] = {
            {{"key", "Comfort"}, {"value", "2"}}, {{"key", "BreedSuppression"}, {"value", "1"}}};
        runtime_data["categories"]["furniture"]["Chair"]["geometry"] = {{"anchor", {12, 12}}};
        live["snapshot_kind"] = "live_house_partial";
        live["furniture"][0]["record_flags_raw"] = 2;
        live["furniture"][0]["placement_rules"] = nullptr;
        live["rooms"][1]["geometry"] = {{"grid_width", 37}, {"grid_height", 11}};
        live["cats"][0]["physical_parts"][0]["birth_defect"] = true;
        autohouse::annotate_live_house(live, autohouse::Catalog(runtime_data));
        check(live["rooms"][1]["catalog"]["id"] == "LargeAttic", "Live dimensions disambiguate Attic");
        check(live["furniture"][0]["attributes"]["Comfort"] == 4.0, "Rare furniture doubles declared effect");
        check(live["furniture"][0]["special_effects"][0]["value"] == 2.0, "Special effects remain separate");
        check(live["cats"][0]["birth_defects"].size() == 1, "Native defect result survives unresolved static metadata");
        auto beta_data=catalog_data();beta_data["game_build_id"]="27136843";
        auto limb=entry("legs:333");limb["tags"]={"animal"};
        beta_data["categories"]["mutations"]["legs:333"]=limb;
        beta_data["categories"]["mutations"]["mouth:-2"]=entry("mouth:-2");
        beta_data["categories"]["abilities"]["Skill"]["class_id"]="Fighter";
        auto beta_saved=saved_house();
        beta_saved["cats"][0]["physical_parts"]={{{"slot","arm_left"},{"part_id",333}},
            {{"slot","mouth"},{"part_id",0xfffffffeu}},{{"slot","arm_right"},{"part_id",333},{"lookup_part_id",0}}};
        autohouse::annotate_saved_house(beta_saved,autohouse::Catalog(beta_data));
        const auto& annotated=beta_saved["cats"][0]["catalog"]["physical_parts"];
        check(annotated[0]["status"]=="resolved"&&annotated[0]["tags"]==json::array({"animal"}),"Beta arms resolve the owning legs resource");
        check(annotated[0]["id"]=="arms:333"&&annotated[0]["resource_id"]=="legs:333","Logical arm target identity stays separate from the resource alias");
        check(annotated[1]["status"]=="resolved"&&annotated[1]["id"]=="mouth:4294967294"&&annotated[1]["resource_id"]=="mouth:-2","Signed beta resource lookup preserves raw policy identity");
        check(annotated[2]["status"]=="unresolved"&&annotated[2]["resource_id"]=="legs:0","Disabled native index does not borrow raw mutation metadata");
        check(beta_saved["cats"][0]["catalog"]["active_skill_slots"][0]["class_id"]=="Fighter","Available source class metadata is retained");
        check(!live["cats"][0]["catalog"]["physical_parts"][1].contains("resource_id"),"Unknown and historical builds retain their original lookup contract");
        auto invalid = catalog_data(); invalid["categories"]["abilities"]["Skill"]["id"] = "Other";
        rejects([&] { autohouse::Catalog value(invalid); }, "Catalog identity mismatch rejected");
        invalid = catalog_data(); invalid["game_build_id"] = "";
        rejects([&] { autohouse::Catalog value(invalid); }, "Empty catalog build rejected");
        invalid = catalog_data(); invalid["categories"]["abilities"]["Skill"]["name"] = nullptr;
        rejects([&] { autohouse::Catalog value(invalid); }, "Malformed localization rejected");
        std::cout << "Static catalog identity, localization, coverage and saved-state boundaries passed\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
