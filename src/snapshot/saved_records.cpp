#include "autohouse/saved_house.h"
#include "binary_reader.h"
#include <windows.h>
#include <lz4.h>
#include <array>
#include <cmath>
#include <set>
#include <vector>

namespace autohouse {
using nlohmann::json;

json decode_house_positions(std::span<const std::uint8_t> blob) {
    BinaryReader input(blob);
    if (input.read<std::uint32_t>() != 0) throw std::runtime_error("Unsupported house_state version");
    const auto count = input.read<std::uint32_t>();
    if (count > 100000 || count > (blob.size() - 8) / 40) throw std::runtime_error("Invalid house_state count");
    json entries = json::array();
    std::set<std::uint64_t> keys;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto key = input.read<std::uint64_t>();
        if (!key || !keys.insert(key).second) throw std::runtime_error("Invalid or duplicate resident ID");
        const auto room = input.text();
        std::array<double, 3> position{};
        for (auto& value : position) {
            value = input.read<double>();
            if (!std::isfinite(value)) throw std::runtime_error("Invalid saved cat position");
        }
        entries.push_back({{"cat_id", std::to_string(key)}, {"room_id", room}, {"saved_position", position}});
    }
    if (input.position != blob.size()) throw std::runtime_error("Unexpected house_state trailing bytes");
    return entries;
}

json decode_saved_cat(std::int64_t key, std::span<const std::uint8_t> blob, std::int64_t day) {
    if (key <= 0 || day < 0) throw std::runtime_error("Invalid cat identity or saved day");
    BinaryReader wrapper(blob);
    const auto length = wrapper.read<std::uint32_t>();
    if (length < 20 || length > 16 * 1024 * 1024 || blob.size() > 16 * 1024 * 1024) throw std::runtime_error("Invalid cat block size");
    std::vector<std::uint8_t> decoded(length);
    const auto unpack = [&](std::size_t start, std::size_t size) {
        return LZ4_decompress_safe(reinterpret_cast<const char*>(blob.data() + start),
            reinterpret_cast<char*>(decoded.data()), static_cast<int>(size), static_cast<int>(length)) == static_cast<int>(length);
    };
    bool valid = unpack(4, blob.size() - 4);
    if (!valid && blob.size() >= 8) {
        const auto packed_size = wrapper.read<std::uint32_t>();
        valid = packed_size == blob.size() - 8 && unpack(8, packed_size);
    }
    if (!valid) throw std::runtime_error("Invalid LZ4 cat record");
    BinaryReader input(decoded);
    if (input.read<std::uint32_t>() != 19) throw std::runtime_error("Unsupported cat format (expected 19)");
    const auto native_id = input.read<std::uint64_t>();
    const auto name_length = input.read<std::uint64_t>();
    if (name_length > 1024 || name_length * 2 > decoded.size() - input.position) throw std::runtime_error("Invalid UTF-16 cat name length");
    std::wstring name;
    for (std::uint64_t i = 0; i < name_length; ++i) name.push_back(static_cast<wchar_t>(input.read<std::uint16_t>()));
    std::string name_utf8;
    if (!name.empty()) {
        const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), nullptr, 0, nullptr, nullptr);
        if (!size) throw std::runtime_error("Invalid UTF-16 cat name");
        name_utf8.resize(size);
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), name_utf8.data(), size, nullptr, nullptr);
    }
    const auto descriptor = input.text();
    const auto sex_a = input.read<std::uint32_t>();
    const auto sex_b = input.read<std::uint32_t>();
    const auto flags = input.read<std::uint64_t>();
    const auto breed = input.text();
    const auto appearance_start = input.position;
    const auto personality_code = input.read<std::uint32_t>();
    // Target serializer 22F725..22F8FC: bb0, bb8, bc0, bc8, bd0,
    // be8, bd8, be0, bf0. IDs occupy the same eight bytes as a double.
    const auto libido = input.read<double>();
    const auto sexuality = input.read<double>();
    const auto lover = input.read<std::int64_t>();
    const auto love = input.read<double>();
    const auto aggression = input.read<double>();
    const auto enemy = input.read<std::int64_t>();
    const auto hate = input.read<double>();
    const auto fertility = input.read<double>();
    for (const auto value : {libido, sexuality, love, aggression, hate, fertility})
        if (!std::isfinite(value)) throw std::runtime_error("Invalid saved personality scalar");
    input.position = appearance_start;
    input.skip(64);
    input.skip(4); // Upper half of fertility, not an appearance scale.
    json parts = json::array();
    static constexpr std::array part_names{"fur", "body", "head", "tail", "leg_left", "leg_right",
        "arm_left", "arm_right", "eye_left", "eye_right", "brow_left", "brow_right", "ear_left", "ear_right", "mouth"};
    parts.push_back({{"slot", part_names[0]}, {"part_id", input.read<std::uint32_t>()}});
    input.skip(8);
    for (std::size_t i = 1; i < part_names.size(); ++i) {
        parts.push_back({{"slot", part_names[i]}, {"part_id", input.read<std::uint32_t>()}});
        input.skip(16);
    }
    input.position = appearance_start;
    input.skip(368);
    const auto voice = input.text();
    input.skip(8); // Preserve the unknown scalar; do not label it a stat or seed.
    std::array<std::int32_t, 7> base{}, level{}, equipment{};
    for (auto* block : {&base, &level, &equipment}) for (auto& stat : *block) stat = input.read<std::int32_t>();
    for (const auto stat : base) if (stat < 1 || stat > 10) throw std::runtime_error("Unexpected base-stat layout");
    const auto combat_state = input.text();
    input.skip(14);
    std::array<std::string, 10> abilities;
    for (auto& ability : abilities) ability = input.text();
    if (abilities[0] != "DefaultMove") throw std::runtime_error("Unexpected ability layout");
    json passives = json::array(), disorders = json::array(), active = json::array();
    for (std::size_t i = 2; i < 6; ++i) active.push_back(abilities[i]);
    for (int i = 0; i < 4; ++i) {
        const auto id = input.text();
        const auto tier = input.read<std::uint32_t>();
        (i < 2 ? passives : disorders).push_back({{"id", id}, {"tier", tier}});
    }
    json lifecycle = nullptr;
    // Format-19 class/history suffix: validate the entire remaining record,
    // rather than choosing a plausible birthday from an arbitrary byte window.
    for (auto offset = input.position; offset + 123 <= decoded.size(); ++offset) {
        try {
            BinaryReader suffix(decoded, offset);
            const auto class_id = suffix.text();
            if (class_id.empty()) continue;
            const auto end = suffix.position;
            const auto level_value = suffix.read<std::uint32_t>();
            suffix.skip(8);
            const auto birth = suffix.read<std::int64_t>();
            const auto death = suffix.read<std::int64_t>();
            const auto history = suffix.read<std::uint64_t>();
            // Build 27561992 starts on day zero with two-day-old adults.
            // The first visitor may also predate day zero. Preserve signed days.
            if (history > decoded.size() || end + 115 + history != decoded.size() || birth < -2 ||
                birth > day || death < -1 || (death >= 0 && death < birth)) continue;
            if (!lifecycle.is_null()) throw std::logic_error("Ambiguous class/history suffix");
            lifecycle = {{"class_id", class_id}, {"level", level_value}, {"birth_day", birth},
                {"death_day", death < 0 ? json(nullptr) : json(death)}, {"age_days", (death < 0 ? day : death) - birth},
                {"old_state_raw", BinaryReader(decoded, end + 36 + history).read<std::uint32_t>()}};
        } catch (const std::logic_error&) { throw; }
          catch (const std::runtime_error&) { continue; }
    }
    if (lifecycle.is_null()) throw std::runtime_error("Class/history suffix could not be validated");
    return {{"id", std::to_string(key)}, {"native_id64", std::to_string(native_id)}, {"name", name_utf8},
        {"format_version", 19}, {"descriptor", descriptor}, {"breed_id", breed}, {"voice_id", voice},
        {"sex_code", sex_a}, {"sex_presentation_code", sex_b}, {"flags_raw", flags},
        {"retired", (flags & 2) != 0}, {"dead_flag", (flags & 32) != 0},
        {"base_stats", base}, {"level_bonuses", level}, {"equipment_bonuses", equipment},
        {"physical_parts", parts}, {"active_skill_slots", active}, {"passive_slots", passives}, {"disorder_slots", disorders},
        {"lifecycle", lifecycle}, {"parents", nullptr}, {"breeding_eligible", nullptr},
        {"personality", {{"code_raw", personality_code}, {"libido_raw", libido}, {"sexuality_raw", sexuality}, {"fertility_raw", fertility}}},
        {"relationships", {{"lover_id_raw", std::to_string(lover)}, {"love_raw", love}, {"enemy_id_raw", std::to_string(enemy)},
            {"hate_raw", hate}, {"aggression_raw", aggression}}}, {"effective_stats", nullptr}};
}

json decode_furniture(std::int64_t key, std::span<const std::uint8_t> blob) {
    BinaryReader input(blob);
    if (input.read<std::uint32_t>() != 1) throw std::runtime_error("Unsupported furniture record");
    const auto id = input.text();
    const auto unknown = input.read<std::uint64_t>();
    const auto room = input.text();
    const auto x = input.read<std::int32_t>();
    const auto y = input.read<std::int32_t>();
    const auto z = input.read<std::uint32_t>();
    const auto flag_a = input.read<std::uint32_t>();
    const auto flag_b = input.read<std::uint32_t>();
    if (input.position != blob.size()) throw std::runtime_error("Unexpected furniture trailing bytes");
    return {{"instance_id", std::to_string(key)}, {"type_id", id}, {"room_id", room},
        {"saved_position", {x, y, z}}, {"unknown_u64", unknown}, {"flags_raw", {flag_a, flag_b}},
        {"attributes", nullptr}, {"locked", nullptr}, {"placement_rules", nullptr}};
}
}
