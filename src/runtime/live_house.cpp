#include "autohouse/live_house.h"
#include "autohouse/recipient.h"
#include "autohouse/expedition_pool.h"
#include "furniture_native.h"
#include "autohouse/test_food.h"
#include "autohouse/beta_inheritance.h"
#include "autohouse/diagnostics.h"
#include "autohouse/management.h"
#include <windows.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace autohouse {
namespace {
using nlohmann::json;
using Stats = std::array<std::int32_t, 7>;
// Read queries used by the game's own character sheet and House simulation.
// They may allocate scratch objects / refresh memoized values, but perform no
// management actions, serialization, RNG draws or gameplay-state changes.
Stats native_stats(std::uintptr_t base, std::uintptr_t data, bool ignore_kitten_penalty = false) {
    using Query = Stats* (__fastcall*)(void*, Stats*, const Stats*, bool, bool);
    Stats result{}, defaults{};
    defaults.fill(-1);
    const auto query = reinterpret_cast<Query>(base + target::rva::cat_stats);
    if (query(reinterpret_cast<void*>(data), &result, &defaults, true, ignore_kitten_penalty) != &result)
        throw std::runtime_error("Unexpected native stat query result");
    return result;
}
bool native_kitten(std::uintptr_t base, std::uintptr_t data) {
    using Query = bool (__fastcall*)(void*);
    return reinterpret_cast<Query>(base + target::rva::cat_is_kitten)(reinterpret_cast<void*>(data));
}
bool native_part_defect(std::uintptr_t base, std::uintptr_t part) {
    using Query = bool (__fastcall*)(void*);
    return reinterpret_cast<Query>(base + target::rva::cat_part_is_defect)(reinterpret_cast<void*>(part));
}
bool native_fur_defect(std::uintptr_t base, std::uint32_t id) {
    using Query = bool (__fastcall*)(std::uint32_t);
    return reinterpret_cast<Query>(base + target::rva::cat_fur_is_defect)(id);
}
// Member offsets follow the exact executable bound by runtime-target.json.
template<class T> T read(std::uintptr_t address) {
    T result{};
    SIZE_T copied{};
    if (!address || !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
        &result, sizeof(result), &copied) || copied != sizeof(result))
        throw std::runtime_error("Unreadable live game field");
    return result;
}
std::uint32_t native_part_definition_type(std::uintptr_t base,std::uint32_t kind,std::uint32_t index) {
    // AC2DC/AE226 form the same 64-bit lookup key used by ABF30/AC0E0.
    // The definition query uses const GON lookup, returning the null node on miss.
    using Query=std::uintptr_t (__fastcall*)(std::uintptr_t,std::uint64_t);
    const auto manager=read<std::uintptr_t>(base + target::rva::resource_manager_slot);
    const auto definition=reinterpret_cast<Query>(base + target::rva::part_resource)(manager,(std::uint64_t(index)<<32)|kind);
    return read<std::uint32_t>(definition+0xa8);
}
std::string text(std::uintptr_t address, bool wide = false) {
    const auto storage = read<std::array<std::uintptr_t, 4>>(address);
    const auto size = storage[2], capacity = storage[3];
    if (size > 65536 || capacity < size) throw std::runtime_error("Invalid live game string");
    const auto data = capacity < (wide ? 8u : 16u) ? address : storage[0];
    if (!wide) {
        std::string value(size, '\0');
        SIZE_T copied{};
        if (size && (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(data),
            value.data(), size, &copied) || copied != size)) throw std::runtime_error("Unreadable live string");
        return value;
    }
    std::wstring value(size, L'\0');
    SIZE_T copied{};
    if (size && (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(data),
        value.data(), size * 2, &copied) || copied != size * 2)) throw std::runtime_error("Unreadable live name");
    if (!size) return {};
    const auto length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(size), nullptr, 0, nullptr, nullptr);
    if (!length) throw std::runtime_error("Invalid live UTF-16 name");
    std::string result(length, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(size), result.data(), length, nullptr, nullptr);
    return result;
}
double scalar(std::uintptr_t address) {
    const auto value = read<double>(address);
    if (!std::isfinite(value)) throw std::runtime_error("Nonfinite live scalar");
    return value;
}
json native_initial_active_pool(std::uintptr_t base,std::uintptr_t director) {
    // Same by-value native string ABI as the BBFB0 pool lookup. Colorless fits
    // SSO, so its destruction never crosses allocator ownership.
    std::array<std::uintptr_t,4> key{};
    std::memcpy(key.data(),"Colorless",9);key[2]=9;key[3]=15;
    using PoolQuery=std::uintptr_t (__fastcall*)(std::uintptr_t,void*);
    const auto pool=reinterpret_cast<PoolQuery>(base + target::rva::initial_active_pool)(read<std::uintptr_t>(base + target::rva::resource_manager_slot),key.data());
    const auto type=read<std::uint32_t>(pool+0xa8);
    auto begin=pool,end=type?pool+0xb0:pool;
    if(type==3||type==4) {
        begin=read<std::uintptr_t>(pool+0x38);end=read<std::uintptr_t>(pool+0x40);
    }
    if(end<begin||(end-begin)%0xb0||(end-begin)/0xb0>4096)
        throw std::runtime_error("Invalid native Colorless GON pool");
    json available=json::array(),unavailable=json::array(),all=json::array();
    using GonString=std::uintptr_t (__fastcall*)(std::uintptr_t,void*);
    using Unlock=bool (__fastcall*)(std::uintptr_t,void*);
    using Destroy=void (__fastcall*)(void*);
    for(auto at=begin;at<end;at+=0xb0) {
        std::array<std::uintptr_t,4> value{};
        reinterpret_cast<GonString>(base + target::rva::gon_read_string)(at,value.data());
        std::string id;
        try{id=text(reinterpret_cast<std::uintptr_t>(value.data()));}
        catch(...){reinterpret_cast<Destroy>(base + target::rva::narrow_string_destroy)(value.data());throw;}
        // The unlock query consumes and destroys the native-allocated by-value string.
        const bool unlocked=reinterpret_cast<Unlock>(base + target::rva::is_unlock_available)(director+0x38,value.data());
        if(id.size()>256)throw std::runtime_error("Native Colorless ID exceeds budget");
        all.push_back(id);(unlocked?available:unavailable).push_back(std::move(id));
    }
    const bool fallback=available.empty();
    return {{"schema",1},{"known",true},{"candidate_ids",fallback?unavailable:available},
        {"class_pool_ids",all},{"fallback_to_unavailable",fallback},
        {"source","native 7D21D0 Colorless pool + C7BE0/23E8D0 unlock partition; no RNG"},
        {"selection","D8820 uniform index after excluding existing active IDs"}};
}
json bytes(std::uintptr_t address, std::size_t size) {
    if (size > 1024 * 1024) throw std::runtime_error("Live array exceeds limit");
    std::vector<std::uint8_t> result(size);
    SIZE_T copied{};
    if (size && (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
        result.data(), size, &copied) || copied != size)) throw std::runtime_error("Unreadable live array");
    return result;
}
// Compare every occupied row, including coefficients, before reusing a decoded
// pedigree. The game can update the pair table without changing its length.
struct PedigreeRows {
    std::array<std::vector<std::uint64_t>,3> tables;
    bool operator==(const PedigreeRows&) const = default;
};
const json& pedigree(std::uintptr_t manager) {
    static thread_local PedigreeRows previous;
    static thread_local json decoded;
    PedigreeRows now;
    const auto copy=[](std::uintptr_t address,void* data,std::size_t length){
        SIZE_T copied{};
        if(length&&(!address||!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),
            data,length,&copied)||copied!=length))throw std::runtime_error("Unreadable pedigree table");
    };
    const auto table = [&](unsigned index,std::uintptr_t offset,std::size_t words) {
        const auto header = read<std::array<std::uint64_t, 4>>(manager + offset);
        const auto capacity = header[3], count = header[2];
        if (capacity > 1000000 || count > capacity) throw std::runtime_error("Invalid live pedigree table size");
        std::vector<unsigned char> controls(capacity+1);
        copy(header[0],controls.data(),controls.size());
        if (controls.back() != 0xff) throw std::runtime_error("Invalid live pedigree control sentinel");
        std::vector<std::uint64_t> raw(capacity*words);
        copy(header[1],raw.data(),raw.size()*sizeof(std::uint64_t));
        auto& rows=now.tables[index];
        rows.reserve(count*words);
        for(std::size_t i=0;i<capacity;++i)if(controls[i]<128)
            rows.insert(rows.end(),raw.data()+i*words,raw.data()+(i+1)*words);
        if(rows.size()!=count*words)throw std::runtime_error("Live pedigree occupied count differs from header");
    };
    table(0,0x38,4);table(1,0x70,3);table(2,0xa8,1);
    if(!decoded.is_null()&&now==previous)return decoded;
    auto coefficient=[](std::uint64_t bits){
        double n{};
        std::memcpy(&n,&bits,sizeof(n));
        if(!std::isfinite(n))throw std::runtime_error("Nonfinite pedigree coefficient");
        return n;
    };
    json nodes = json::array(), pairs = json::array(), members = json::array();
    std::set<std::int64_t> ids, membership_ids;
    std::set<std::pair<std::int64_t, std::int64_t>> keys;
    const auto parent = [](std::int64_t id) { return id > 0 ? json(std::to_string(id)) : json(nullptr); };
    for(std::size_t i=0;i<now.tables[0].size();i+=4){
        const auto* row=now.tables[0].data()+i;
        const std::int64_t id=row[0],a=row[1],b=row[2];
        if (id <= 0 || id == a || id == b || !ids.insert(id).second) throw std::runtime_error("Invalid live pedigree node");
        nodes.push_back({{"id", std::to_string(id)}, {"parent_a", parent(a)}, {"parent_b", parent(b)},
            {"parent_a_id_raw", std::to_string(a)}, {"parent_b_id_raw", std::to_string(b)},
            {"stored_coefficient_raw", coefficient(row[3])}, {"native_inbreeding_coefficient", coefficient(row[3])}, {"confirmed_founder", false}});
    }
    for(std::size_t i=0;i<now.tables[1].size();i+=3){
        const auto* row=now.tables[1].data()+i;
        const std::int64_t a=row[0],b=row[1];
        if (!keys.emplace(a, b).second) throw std::runtime_error("Duplicate live pedigree pair");
        pairs.push_back({{"cat_a_id_raw", std::to_string(a)}, {"cat_b_id_raw", std::to_string(b)},
            {"stored_coefficient_raw", coefficient(row[2])}, {"both_nodes_present", ids.contains(a) && ids.contains(b)}});
    }
    for(const std::int64_t id:now.tables[2]){
        if (!membership_ids.insert(id).second) throw std::runtime_error("Duplicate live pedigree member");
        members.push_back(std::to_string(id));
    }
    std::sort(nodes.begin(), nodes.end(), [](const json& a, const json& b) {
        return std::stoll(a.at("id").get<std::string>()) < std::stoll(b.at("id").get<std::string>());
    });
    std::sort(pairs.begin(), pairs.end(), [](const json& a, const json& b) {
        return std::pair{a.at("cat_a_id_raw").get<std::string>(), a.at("cat_b_id_raw").get<std::string>()} <
            std::pair{b.at("cat_a_id_raw").get<std::string>(), b.at("cat_b_id_raw").get<std::string>()};
    });
    std::sort(members.begin(), members.end());
    json fresh={
        {"metadata", {{"source", "live_cat_manager"}, {"coefficient_semantics_verified", true},
            {"coefficient_model", "Native kinship recurrence with the game's zero fallback for absent ancestors"},
            {"founder_policy", "unknown founders remain unconfirmed"},
            {"membership_semantics_verified", false}, {"node_count", nodes.size()}, {"pair_count", pairs.size()}}}};
    fresh["nodes"]=std::move(nodes);
    fresh["pair_coefficients_raw"]=std::move(pairs);
    fresh["membership_ids_raw"]=std::move(members);
    previous=std::move(now);decoded=std::move(fresh);
    return decoded;
}
json effects(std::uintptr_t address) {
    const auto begin = read<std::uintptr_t>(address), end = read<std::uintptr_t>(address + 8);
    if (end < begin || (end - begin) % 0x28 || (end - begin) / 0x28 > 10000)
        throw std::runtime_error("Invalid live effect list");
    json result = json::array();
    for (auto entry = begin; entry < end; entry += 0x28)
        result.push_back({{"id", text(entry)}, {"value", scalar(entry + 0x20)}});
    return result;
}
json native_inheritance_rules(std::uintptr_t base, std::uintptr_t effect_vector) {
    // AD400 applies enums 0..16 to these defaults. Enum 16 starts at 2*F
    // in a birth; querying at zero exports its additive room offset instead.
    using Apply = void (__fastcall*)(std::uintptr_t, unsigned, double*);
    const auto apply = reinterpret_cast<Apply>(base + target::rva::apply_room_effect);
    std::array<double,17> values{.2,.02,.05,.15,.15,.02,1.,1.,0.,1.,1.,0.,1.,1.,0.,0.,0.};
    for (unsigned i=0; i<values.size(); ++i) {
        if(effect_vector)apply(effect_vector, i, &values[i]);
        if (!std::isfinite(values[i])) throw std::runtime_error("Nonfinite native inheritance effect");
    }
    double new_disorder_sentinel = 1.;
    if(effect_vector)apply(effect_vector, 5, &new_disorder_sentinel);
    return {{"schema", 1}, {"source", "Native AD400 defaults and room effect application; no RNG"},
        {"parameters_at_zero_coi", values}, {"suppress_new_disorder", new_disorder_sentinel == 0.},
        {"parameter_16_semantics", "add to 2*offspring_native_coi; not a probability"}};
}
json genetic_parts(std::uintptr_t base,std::uintptr_t data) {
    json parts=json::array();
    const auto fur=read<std::uint32_t>(data+0x78);
    parts.push_back({{"slot","fur"},{"part_id",fur},{"birth_defect",native_fur_defect(base,fur)},
        {"native_kind_code",10},{"native_definition_type",native_part_definition_type(base,10,fur)}});
    static constexpr std::array slots{"body","head","tail","leg_left","leg_right","arm_left","arm_right",
        "eye_left","eye_right","brow_left","brow_right","ear_left","ear_right","mouth"};
    for(unsigned i=0;i<slots.size();++i) {
        const auto kind=read<std::uint32_t>(data+0x8c+i*0x54);
        const auto id=read<std::uint32_t>(data+0x90+i*0x54);
        const auto enabled=read<std::uint8_t>(data+0xa4+i*0x54)!=0;
        const auto index=enabled?id:0;
        parts.push_back({{"slot",slots[i]},{"part_id",id},{"native_index_enabled",enabled},{"lookup_part_id",index},
            {"native_kind_code",kind},{"native_definition_type",native_part_definition_type(base,kind,index)},
            {"birth_defect",native_part_defect(base,data+0x8c+i*0x54)}});
    }
    return parts;
}
json raw_relationships(std::uintptr_t data);
json genetic_cat(std::uintptr_t base,std::uintptr_t data,bool include_competition=false) {
    json active=json::array(),passive=json::array(),disorder=json::array();
    for(unsigned i=0;i<4;++i)active.push_back(text(data+0x810+i*0x20));
    for(unsigned i=0;i<4;++i) {
        const auto slot=data+0x910+i*0x28;
        (i<2?passive:disorder).push_back({{"id",text(slot)},{"tier",read<std::uint32_t>(slot+0x20)}});
    }
    json result={{"id",std::to_string(read<std::uint64_t>(data+0xc48))},
        {"sex_code",read<std::uint32_t>(data+0x58)},{"sex_presentation_code",read<std::uint32_t>(data+0x5c)},
        {"base_stats",read<Stats>(data+0x6f0)},{"physical_parts",genetic_parts(base,data)},
        {"active_skill_slots",active},{"passive_slots",passive},{"disorder_slots",disorder},
        {"native_has_class_active",reinterpret_cast<bool (__fastcall*)(std::uintptr_t)>(base + target::rva::cat_has_class_active)(data)},
        {"native_has_class_passive",reinterpret_cast<bool (__fastcall*)(std::uintptr_t)>(base + target::rva::cat_has_class_passive)(data)},
        {"native_inbreeding_coefficient",scalar(data+0xc50)},
        {"personality",{{"libido_raw",scalar(data+0xbb8)},{"sexuality_raw",scalar(data+0xbc0)},{"fertility_raw",scalar(data+0xbf0)}}}};
    if(include_competition) {
        result["effective_stats"]=native_stats(base,data);result["relationships"]=raw_relationships(data);
        result["is_kitten"]=native_kitten(base,data);
        result["native_no_breed"]=(read<std::uint64_t>(data+0xbf8)&0x200000)!=0;
        result["birth_day"]=read<std::int64_t>(data+0xc38);
        result["injury_counts"]=read<std::array<std::int32_t,16>>(data+0x744);
    }
    return result;
}
json grid(std::uintptr_t base, std::uintptr_t address) {
    const auto width = read<std::uint32_t>(address + 0xf0), height = read<std::uint32_t>(address + 0xf4);
    if (width < 2 || height < 2 || width > 1000 || height > 1000) throw std::runtime_error("Invalid live room grid dimensions");
    using Query = void* (__fastcall*)(void*);
    // Same cache queries the House UI uses. This only updates derived caches.
    reinterpret_cast<Query>(base + target::rva::refresh_room_effects)(reinterpret_cast<void*>(address));
    reinterpret_cast<Query>(base + target::rva::refresh_population_comfort)(reinterpret_cast<void*>(address));
    auto entries = effects(address + 0x140);
    json attributes = {{"Comfort", 0.0}, {"Appeal", 0.0}, {"Health", 0.0}, {"Stimulation", 0.0},
        {"Mutation", 0.0}, {"Evolution", 0.0}, {"FoodStorage", 0.0}};
    for (const auto& effect : entries) {
        const auto key = effect.at("id").get<std::string>();
        if (attributes.contains(key)) attributes[key] = effect.at("value");
    }
    auto effective = attributes;
    effective["Comfort"] = (scalar(address + 0x120) - 1.0) * 10.0;
    const auto flag = [&](const char* name) {
        for (const auto& effect : entries) if (effect.at("id") == name) return effect.at("value").get<double>() != 0.;
        return false; // The native boolean effect query uses the value of the first match.
    };
    using EffectSum = double (__fastcall*)(std::uintptr_t, std::uintptr_t, unsigned, std::uintptr_t);
    constexpr unsigned prevent_incest_enum = 0x27; // The night caller uses hex 27 (39 decimal), not enum 27.
    const auto aversion = reinterpret_cast<EffectSum>(base + target::rva::sum_room_effect)(address + 0x140, 0, prevent_incest_enum, 0);
    if (!std::isfinite(aversion)) throw std::runtime_error("Nonfinite native PreventIncest effect");
    // The native query caches by the manager revision. Preserve
    // that observed value and independently apply its exact native formula
    // to a local scalar so post-move planning does not reuse a stale cache.
    const auto population=read<std::uint32_t>(address+0x6c);
    double population_comfort=1.-.1*static_cast<double>(population>4?population-4:0u);
    reinterpret_cast<void (__fastcall*)(std::uintptr_t,unsigned,double*)>(base + target::rva::apply_room_effect)(address+0x140,0x1c,&population_comfort);
    if(!std::isfinite(population_comfort))throw std::runtime_error("Nonfinite native population Comfort");
    const auto support_width = read<std::uint32_t>(address + 0x100), support_height = read<std::uint32_t>(address + 0x104);
    if (support_width > 1000 || support_height > 1000) throw std::runtime_error("Invalid live support grid dimensions");
    return {{"id", text(address + 0x40)}, {"resident_count", read<std::uint32_t>(address + 0x6c)},
        {"geometry", {{"grid_width", width}, {"grid_height", height}, {"includes_border", true},
            {"support_grid", {{"width", support_width}, {"height", support_height},
                {"cells_raw", bytes(read<std::uintptr_t>(address + 0xf8), static_cast<std::size_t>(support_width) * support_height)}}},
            {"collision_cells_raw", bytes(read<std::uintptr_t>(address + 0xe8), static_cast<std::size_t>(width) * height)}}},
        {"effects", entries}, {"native_inheritance_rules", native_inheritance_rules(base, address + 0x140)},
        {"comfort_population_penalty_applied", true},
        {"base_attributes", attributes}, {"effective_attributes", effective},
        {"native_birth_rules", {{"source", "Refreshed native room effects used by the night settlement routine"},
            {"comfort_multiplier", scalar(address + 0x120)}, {"kinship_aversion", aversion}, {"kinship_aversion_effect_enum", prevent_incest_enum},
            {"comfort_multiplier_for_population",population_comfort},{"comfort_effect_enum",0x1c},
            {"comfort_cache_matches_population",std::abs(population_comfort-scalar(address+0x120))<1e-10},
            {"allow_gay_kittens", flag("AllowGayKittens")}, {"prevent_kittens", flag("PreventKittens")},
            {"breed_suppression", flag("BreedSuppression")},
            {"remove_kitten_limit", flag("RemoveKittenLimit")}}}};
}
json furniture_record(std::uintptr_t record) {
    return {{"instance_id", std::to_string(read<std::uint64_t>(record))}, {"type_id", text(record + 8)},
        {"room_id", text(record + 0x30)},
        {"record_flags_raw", read<std::uint64_t>(record + 0x28)},
        {"live_position_xy", read<std::array<std::int32_t, 2>>(record + 0x50)},
        {"attributes", nullptr}, {"locked", nullptr}, {"placement_rules", nullptr}};
}
json furniture(std::uintptr_t address) {
    auto result = furniture_record(read<std::uintptr_t>(address + target::offset::furniture_record));
    result["placement_rules"] = {{"grid_width", 24}, {"grid_height", 24}, {"anchor", {12, 12}},
        {"collision_cells_raw", bytes(read<std::uintptr_t>(address + target::offset::furniture_collision_grid), 24 * 24)}};
    const auto transform = read<std::uintptr_t>(address + 0x38);
    result["transform"] = {{"world_position", read<std::array<double, 3>>(transform + 0x80)},
        {"rotation_raw", scalar(transform + 0xa8)}, {"scale", read<std::array<double, 2>>(transform + 0xb8)}};
    return result;
}
json raw_relationships(std::uintptr_t data) {
    return {{"lover_id_raw", std::to_string(read<std::int64_t>(data + 0xbc8))},
        {"love_raw", scalar(data + 0xbd0)}, {"enemy_id_raw", std::to_string(read<std::int64_t>(data + 0xbd8))},
        {"hate_raw", scalar(data + 0xbe0)}, {"aggression_raw", scalar(data + 0xbe8)}};
}
json save_on_quit_observation(std::uintptr_t base, std::uintptr_t director) {
    // Scene vector is the same verified MewUI source. The component identities
    // below come from RTTI and the owning native quit-save guards.
    const auto root = read<std::uintptr_t>(director + 0x28);
    const auto begin = read<std::uintptr_t>(root), end = read<std::uintptr_t>(root + 8);
    if (end < begin || (end - begin) % 8 || (end - begin) / 8 > 10000)
        throw std::runtime_error("Invalid scene vector for quit-save observation");
    json scenes = json::array();
    for (auto cursor = begin; cursor < end; cursor += 8) {
        const auto scene = read<std::uintptr_t>(cursor);
        if (!scene) continue;
        json entry{{"name", text(scene + 0x4b8)}, {"native_skip_component_scan", read<std::uint8_t>(scene + 0x4db) != 0},
            {"components", json::array()}};
        const auto list = read<std::uintptr_t>(scene + 0x18);
        const auto count = read<std::uint32_t>(list + 4);
        if (count > read<std::uint32_t>(list) || count > 100000)
            throw std::runtime_error("Invalid scene components for quit-save observation");
        const auto entries = read<std::uintptr_t>(list + 8);
        for (unsigned i = 0; i < count; ++i) {
            const auto component = read<std::uintptr_t>(entries + i * 8);
            if (!component) continue;
            const auto vtable = read<std::uintptr_t>(component);
            if (vtable == base + target::vtable::AutoSaveOnQuitPreventer) entry["components"].push_back({{"type", "AutoSaveOnQuitPreventer"}});
            if (vtable == base + target::vtable::Tutorial) entry["components"].push_back({{"type", "Tutorial"},
                {"native_quit_guard_c8_nonzero", read<std::uintptr_t>(component + 0xc8) != 0}});
            if (vtable == base + target::vtable::InventoryScreen2) entry["components"].push_back({{"type", "InventoryScreen2"}});
            if (vtable == base + target::vtable::Shop) entry["components"].push_back({{"type", "Shop"}});
            if (vtable == base + target::vtable::House) entry["components"].push_back({{"type", "House"}});
            if (vtable == base + target::vtable::PauseMenu) entry["components"].push_back({{"type", "PauseMenu"}});
            if (vtable == base + target::vtable::TransitionScene) entry["components"].push_back({{"type", "TransitionScene"},
                {"native_quit_guard_38_nonzero", read<std::uint8_t>(component + 0x38) != 0}});
        }
        scenes.push_back(std::move(entry));
    }
    return {{"schema_version", 1}, {"source", "Native guarded quit-save branch observations"}, {"scenes", scenes}};
}
json cat(std::uintptr_t base, std::uint64_t id, std::uintptr_t data) {
    if (read<std::uint64_t>(data + 0xc48) != id) throw std::runtime_error("Live cat key differs from object identity");
    const auto flags = read<std::uint64_t>(data + 0xbf8);
    const bool kitten = native_kitten(base, data);
    const bool alive = read<std::uint8_t>(data + 0x7ac) == 0;
    const auto fertility = scalar(data + 0xbf0);
    const auto sex_code = read<std::uint32_t>(data + 0x58);
    if (sex_code > 2) throw std::runtime_error("Unknown beta native sex code");
    const auto sexuality = scalar(data + 0xbc0);
    const auto orientation = sexuality < .1 ? "straight" : sexuality > .9 ? "gay" : "bi";
    const bool ordinary = sex_code != 2 && sexuality < .1;
    const auto injuries = read<std::array<std::int32_t, 16>>(data + 0x744);
    for (auto count : injuries) if (count < 0) throw std::runtime_error("Negative live injury count");
    json abilities = json::array(), passives = json::array(), disorders = json::array();
    for (unsigned i = 0; i < 4; ++i) abilities.push_back(text(data + 0x810 + i * 0x20));
    for (unsigned i = 0; i < 4; ++i) {
        const auto slot = data + 0x910 + i * 0x28;
        (i < 2 ? passives : disorders).push_back({{"id", text(slot)}, {"tier", read<std::uint32_t>(slot + 0x20)}});
    }
    const auto parts=genetic_parts(base,data);
    json equipment = json::array();
    for (unsigned i = 0; i < 5; ++i) {
        const auto slot = data + 0x9b0 + i * 0x60;
        equipment.push_back({{"slot", i}, {"instance_id_raw", std::to_string(read<std::int64_t>(slot))}, {"type_id", text(slot + 8)}});
    }
    return {{"id", std::to_string(id)}, {"native_id64", std::to_string(read<std::uint64_t>(data))},
        {"name", text(data + 0x18, true)}, {"descriptor", text(data + 0x38)},
        {"sex_code", sex_code}, {"sex", sex_code == 0 ? "male" : sex_code == 1 ? "female" : "neutral"},
        {"sex_presentation_code", read<std::uint32_t>(data + 0x5c)},
        {"sexuality_label", orientation}, {"breeding_type", ordinary ? "ordinary" : "special"},
        {"breeding_type_source", "native character-sheet labels E8ED8/E8EFC; straight <0.1, gay >0.9; neutral is special"},
        {"can_sire", ordinary ? json(sex_code == 0) : json(nullptr)},
        {"can_bear", ordinary ? json(sex_code == 1) : json(nullptr)},
        {"flags_raw", flags}, {"retired", (flags & 2) != 0}, {"dead_flag", (flags & 32) != 0},
        {"breed_id", text(data + 0xb90)}, {"voice_id", text(data + 0x6c8)},
        {"base_stats", read<std::array<std::int32_t, 7>>(data + 0x6f0)},
        {"level_bonuses", read<std::array<std::int32_t, 7>>(data + 0x70c)},
        {"equipment_bonuses", read<std::array<std::int32_t, 7>>(data + 0x728)},
        {"physical_parts", parts}, {"active_skill_slots", abilities}, {"passive_slots", passives}, {"disorder_slots", disorders},
        {"native_has_class_active", reinterpret_cast<bool (__fastcall*)(std::uintptr_t)>(base + target::rva::cat_has_class_active)(data)},
        {"native_has_class_passive", reinterpret_cast<bool (__fastcall*)(std::uintptr_t)>(base + target::rva::cat_has_class_passive)(data)},
        {"equipment_slots", equipment},
        {"personality", {{"code_raw", read<std::uint32_t>(data + 0xbb0)}, {"libido_raw", scalar(data + 0xbb8)}, {"sexuality_raw", sexuality}, {"fertility_raw", fertility}}},
        {"relationships", raw_relationships(data)},
        {"lifecycle", {{"class_id", text(data + 0xc10)}, {"level", read<std::uint32_t>(data + 0xc30)},
            {"birth_day", read<std::int64_t>(data + 0xc38)}, {"death_day_raw", read<std::int64_t>(data + 0xc40)},
            {"old_state_raw", read<std::uint32_t>(data + 0xc34)}}},
        {"effective_stats", native_stats(base, data)}, {"is_kitten", kitten}, {"alive", alive},
        {"display_stats", native_stats(base, data, true)},
        {"effective_stats_context", "native query including kitten penalty; display_stats omits that penalty"},
        {"injury_counts", injuries}, {"injured", std::any_of(injuries.begin(), injuries.end(), [](auto n) { return n > 0; })},
        {"native_no_breed", (flags & 0x200000) != 0},
        {"breeding_eligible", alive && !kitten && (flags & 0x200000) == 0 && fertility > 0},
        {"breeding_eligibility_scope", "individual adult/alive/no-breed/positive-fertility gates; pair compatibility and room constraints are separate"}};
}
const json& native_pair_inputs(std::uintptr_t base, std::uintptr_t manager, std::uintptr_t house,
    const json& cats, const json& lineage, const json& identity, const std::map<std::uint64_t, std::uintptr_t>& loaded) {
    // Only stable IDs and JSON survive this call. The key includes every CatData
    // input used by D7600 plus genealogy, current effective stats and context.
    // Reuse avoids O(N^2) native stat/kinship queries on unchanged observations.
    static thread_local json previous_key, previous_readout;
    json key{{"house_identity", house}, {"identity", identity}, {"cats", cats}, {"pedigree", lineage.at("nodes")}};
    if (key == previous_key) return previous_readout;
    if (cats.size() > 512) {
        json values = json::object();
        for (const auto& cat : cats) values[cat.at("id").get<std::string>()] =
            {{"compatibility", nullptr}, {"native_pair_kinship", nullptr}};
        previous_key = std::move(key);
        previous_readout = {{"values", std::move(values)}, {"metadata", {{"complete", false},
            {"source", "native pair query budget exceeded; basic M0 observation is retained"},
            {"score_is_probability", false}, {"aversion_probes", json::array()}}}};
        return previous_readout;
    }
    const auto started = GetTickCount64();
    using Compatibility = double (__fastcall*)(std::uintptr_t, std::uintptr_t, double);
    using Kinship = double (__fastcall*)(std::uintptr_t, std::int64_t, std::int64_t);
    const auto compatibility = reinterpret_cast<Compatibility>(base + target::rva::directional_compatibility);
    const auto kinship = reinterpret_cast<Kinship>(base + target::rva::pair_kinship);
    json values = json::object(), probes = json::array();
    unsigned pair_index = 0;
    // D7600 and the pedigree lookup depend only on the two unchanged records,
    // context and lineage. Reuse surviving pairs only after an exact deletion.
    bool subset=previous_key.is_object()&&previous_key.at("house_identity")==house&&
        previous_key.at("identity")==identity&&previous_key.at("pedigree")==lineage.at("nodes")&&
        previous_key.at("cats").size()==cats.size()+1&&previous_readout.at("metadata").at("complete")==true;
    if(subset){
        std::map<std::string,const json*> old;
        for(const auto& cat:previous_key.at("cats"))old.emplace(cat.at("id").get<std::string>(),&cat);
        for(const auto& cat:cats){
            auto it=old.find(cat.at("id").get_ref<const std::string&>());
            if(it==old.end()||*it->second!=cat){subset=false;break;}
            old.erase(it);
        }
        if(subset&&old.size()==1){
            values=previous_readout.at("values");
            const auto& removed=old.begin()->first;
            values.erase(removed);
            for(auto& v:values){
                v.at("compatibility").erase(removed);
                v.at("native_pair_kinship").erase(removed);
            }
        }else subset=false;
    }
    if(!subset)for (const auto& a : cats) {
        const auto id = a.at("id").get<std::string>();
        values[id] = {{"compatibility", {{id, 0.}}}, {"native_pair_kinship", json::object()}};
    }
    const auto checked = [](double v) { if (!std::isfinite(v)) throw std::runtime_error("Nonfinite native breeding query");return v; };
    for (std::size_t i = 0; i < cats.size(); ++i) for (std::size_t j = i + 1; j < cats.size(); ++j) {
        if(subset&&pair_index%127!=0){++pair_index;continue;}
        const auto a = cats[i].at("id").get<std::string>(), b = cats[j].at("id").get<std::string>();
        const auto id_a = std::stoll(a), id_b = std::stoll(b);
        const auto data_a = loaded.at(id_a), data_b = loaded.at(id_b);
        const auto k = checked(kinship(manager + 0x38, id_a, id_b));
        if (k < 0. || k > 1.) throw std::runtime_error("Native kinship outside verified range");
        values[a]["native_pair_kinship"][b] = values[b]["native_pair_kinship"][a] = k;
        values[a]["compatibility"][b] = checked(compatibility(data_a, data_b, 0.));
        values[b]["compatibility"][a] = checked(compatibility(data_b, data_a, 0.));
        if (pair_index++ % 127 == 0) {
            probes.push_back({{"parent_a", a}, {"parent_b", b}, {"kinship_aversion", 1.},
                {"a_to_b", checked(compatibility(data_a, data_b, 1.))},
                {"b_to_a", checked(compatibility(data_b, data_a, 1.))}});
        }
    }
    json result{{"values", std::move(values)}, {"metadata", {{"complete", true}, {"source", "Native directional score at aversion=0 and native pair kinship; no RNG draws"},
        {"score_is_probability", false}, {"pair_count", pair_index}, {"query_elapsed_ms", GetTickCount64() - started},
        {"room_adjustment", "room PreventIncest and sqrt(Comfort multiplier) apply separately; individual eligibility and candidate limits also apply"},
        {"aversion_probes", std::move(probes)}}}};
    previous_key = std::move(key);previous_readout = std::move(result);return previous_readout;
}
bool room_effects_query_matches(std::uintptr_t base) {
    const auto slot = base + target::vtable::FurnitureGrid + target::offset::room_effects_vtable_slot;
    return read<std::uintptr_t>(slot) == base + target::rva::refresh_room_effects;
}
}

bool verify_live_layout(std::uintptr_t base) {
    // Exact instruction bytes, in addition to the caller's full EXE fingerprint.
    const auto& signatures = target::native_read_checks;
    for (const auto& [offset, expected] : signatures)
        for (std::size_t i = 0; i < expected.size(); ++i)
            if (read<std::uint8_t>(base + offset + i) != expected[i]) return false;
    return room_effects_query_matches(base);
}

nlohmann::json read_save_on_quit_observation(std::uintptr_t base) {
    return save_on_quit_observation(base, read<std::uintptr_t>(base + target::rva::director_slot));
}

static std::uintptr_t house_component(std::uintptr_t base, std::uintptr_t expected_scene) {
    const auto director = read<std::uintptr_t>(base + target::rva::director_slot);
    const auto root = read<std::uintptr_t>(director + 0x28);
    const auto begin = read<std::uintptr_t>(root), end = read<std::uintptr_t>(root + 8);
    std::uintptr_t receiver{};
    for (auto cursor = begin; cursor < end; cursor += 8) {
        const auto scene = read<std::uintptr_t>(cursor);
        if (!scene || text(scene + 0x4b8) != "House" || read<std::uint8_t>(scene + 0x4db)) continue;
        if (expected_scene && scene != expected_scene) throw std::runtime_error("House scene changed");
        const auto list = read<std::uintptr_t>(scene + 0x18), entries = read<std::uintptr_t>(list + 8);
        const auto count = read<std::uint32_t>(list + 4);
        if (count > read<std::uint32_t>(list) || count > 100000) throw std::runtime_error("Invalid House component list");
        for (unsigned i = 0; i < count; ++i) {
            const auto component = read<std::uintptr_t>(entries + i * 8);
            if (component && read<std::uintptr_t>(component) == base + target::vtable::House) {
                if (receiver) throw std::runtime_error("House component is not unique");
                // The guarded save and its scene queries only use the common
                // Component +18 entity / +28 director header. No PauseMenu
                // fields or receiver virtual calls occur in that full routine.
                // Its native PauseMenu is transient; use the verified live House
                // Component context with the identical scene/director chain.
                const auto entity = read<std::uintptr_t>(component + 0x18);
                if (read<std::uintptr_t>(entity + 8) != scene || read<std::uintptr_t>(component + 0x20) != scene ||
                    read<std::uintptr_t>(component + 0x28) != root || read<std::uintptr_t>(scene) != root)
                    throw std::runtime_error("House component context differs from the observed scene root");
                receiver = component;
            }
        }
    }
    if (!receiver) throw std::runtime_error("House component unavailable");
    return receiver;
}

nlohmann::json request_native_house_save(std::uintptr_t base) {
    const auto observation = read_save_on_quit_observation(base);
    if (const auto blocker = native_save_blocker(observation); !blocker.empty()) throw std::runtime_error(blocker);
    const auto receiver = house_component(base, 0);
    using Save = void (__fastcall*)(std::uintptr_t);
    reinterpret_cast<Save>(base + target::rva::request_guarded_save)(receiver);
    return {{"status", "native_guarded_request_returned"}, {"game_save_requested", true},
        {"disk_readback_verified", false}, {"guard_overrides", false}};
}

std::map<std::string,std::string> read_placed_pickups(std::uintptr_t base, std::uintptr_t house,
    const std::string& save_id, std::int64_t day) {
    const auto director = read<std::uintptr_t>(base + target::rva::director_slot);
    if (read<std::uint8_t>(house + 0x4b0) || text(director + 0x548) != save_id ||
        read<std::int64_t>(director + 0x580) != day)
        throw std::runtime_error("House/save/day changed during pickups");
    const auto manager = read<std::uintptr_t>(director + 0x5a0);
    const auto count = read<std::uint32_t>(manager + 0x3c);
    const auto items = read<std::uintptr_t>(manager + 0x40);
    if (count > 100000) throw std::runtime_error("Invalid live furniture count");
    std::map<std::string,std::string> placed;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto record = read<std::uintptr_t>(items + i * 8);
        if (text(record + 8) != "poop") continue;
        const auto room = text(record + 0x30);
        if (!room.empty() && !placed.emplace(std::to_string(read<std::uint64_t>(record)),room).second)
            throw std::runtime_error("Duplicate live pickup");
    }
    return placed;
}

std::vector<std::uint64_t> house_activity(std::uintptr_t base,std::uintptr_t house,bool placement) {
    if(read<std::uint8_t>(house+0x4b0))throw std::runtime_error("House is being destroyed");
    const auto director=read<std::uintptr_t>(base+target::rva::director_slot);
    const auto manager=read<std::uintptr_t>(director+0x5a0);
    const auto list=read<std::uintptr_t>(house+0x18);
    const auto n=read<std::uint32_t>(list+4);
    if(n>100000||n>read<std::uint32_t>(list))throw std::runtime_error("Invalid House component list");
    std::vector<std::uint64_t> key{read<std::uint64_t>(director+0x580),read<std::uint32_t>(manager+0x3c),
        read<std::uint64_t>(manager+0xb0)};
    // Include current recipient availability in the cheap invalidation key.
    const auto progress=read<std::uintptr_t>(director+0x5a8);
    if(progress)for(const auto& npc:recipients){
        const auto row=progress+0x48+npc.index*0x78;
        key.push_back(read<std::uint8_t>(row+0x48));
        key.push_back(read<std::uint16_t>(row+0x50));
        key.push_back(read<std::uint32_t>(row+0x40));
    }
    if(!placement)return key;
    // Ignore animated transforms. Changes in membership or grid placement wake
    // the full observer. No native functions, pedigree, catalog or pair queries.
    std::vector<std::uintptr_t> items(n);
    SIZE_T bytes=0;
    if(n&&(!ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(read<std::uintptr_t>(list+8)),
          items.data(),n*sizeof(std::uintptr_t),&bytes)||bytes!=n*sizeof(std::uintptr_t)))
        throw std::runtime_error("Unreadable House list");
    std::map<std::uintptr_t,std::uint64_t> rooms;
    for(auto object:items)if(object){
        const auto vt=read<std::uintptr_t>(object);
        if(vt==base+target::vtable::HouseCat&&read<std::uint8_t>(object+0x88)){
            key.push_back(read<std::uint64_t>(object+0x80));
            const auto room=read<std::uintptr_t>(object+0xe8);
            if(room&&!rooms.contains(room)){
                const auto type=read<std::uintptr_t>(room);
                if(type!=base+target::vtable::FurnitureGrid&&type!=base+target::vtable::ButchBox&&type!=base+target::vtable::HousePipe)
                    throw std::runtime_error("Unknown room during activity check");
                rooms[room]=std::hash<std::string>{}(text(room+0x40));
            }
            key.push_back(room?rooms.at(room):0);
        }else if(vt==base+target::vtable::FurniturePiece){
            const auto record=read<std::uintptr_t>(object+target::offset::furniture_record);
            if(record){
                key.push_back(read<std::uint64_t>(record));
                key.push_back(read<std::uint64_t>(record+0x50));
                key.push_back(std::hash<std::string>{}(text(record+0x30)));
            }
        }else if(vt==base+target::vtable::ButchBox)key.push_back(read<std::uint8_t>(object+0xf0));
    }
    return key;
}

static std::map<std::uint64_t,std::uintptr_t> loaded_cats(std::uintptr_t manager) {
    // Walk the already-loaded map. D7220 also has lazy-load paths: never call it.
    const auto head = read<std::uintptr_t>(manager + 0xf0);
    std::map<std::uint64_t, std::uintptr_t> loaded;
    std::set<std::uintptr_t> visited;
    for (auto node = read<std::uintptr_t>(head); node != head; node = read<std::uintptr_t>(node)) {
        if (visited.size() >= 100000 || !visited.insert(node).second) throw std::runtime_error("Invalid live cat cache list");
        const auto id = read<std::uint64_t>(node + 0x10);
        if (!loaded.emplace(id, read<std::uintptr_t>(node + 0x18)).second) throw std::runtime_error("Duplicate live cat cache key");
    }
    return loaded;
}

nlohmann::json read_live_house_cats(std::uintptr_t base, std::uintptr_t house) {
    if (read<std::uint8_t>(house + 0x4b0)) throw std::runtime_error("House is being destroyed");
    const auto director = read<std::uintptr_t>(base + target::rva::director_slot);
    const auto manager = read<std::uintptr_t>(director + 0x598);
    const auto& lineage = pedigree(manager);
    std::map<std::string, const json*> parents;
    for (const auto& node : lineage.at("nodes")) parents.emplace(node.at("id").get<std::string>(), &node);
    const auto loaded = loaded_cats(manager);
    const auto list = read<std::uintptr_t>(house + 0x18);
    const auto capacity = read<std::uint32_t>(list), count = read<std::uint32_t>(list + 4);
    const auto components = read<std::uintptr_t>(list + 8);
    if (count > capacity || count > 100000) throw std::runtime_error("Invalid House component list");
    json cats = json::array(), rooms = json::array(), pieces = json::array();
    json auxiliary = json::array();
    std::uintptr_t adventure_box{};
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto component = read<std::uintptr_t>(components + i * sizeof(void*));
        if (!component) continue;
        const auto type = read<std::uintptr_t>(component);
        if (type == base + target::vtable::ButchBox || type == base + target::vtable::HousePipe) {
            auxiliary.push_back({{"id", text(component + 0x40)}, {"cat_count", read<std::uint32_t>(component + 0x6c)}});
            if (type == base + target::vtable::ButchBox) adventure_box = component;
        }
    }
    std::set<std::uint64_t> ids;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto component = read<std::uintptr_t>(components + i * sizeof(void*));
        if (!component) continue;
        const auto vtable = read<std::uintptr_t>(component);
        if (vtable == base + target::vtable::FurnitureGrid) rooms.push_back(grid(base, component));
        if (vtable == base + target::vtable::FurniturePiece && read<std::uintptr_t>(component + target::offset::furniture_record)) pieces.push_back(furniture(component));
        if (vtable != base + target::vtable::HouseCat) continue;
        if (!read<std::uint8_t>(component + 0x88)) continue; // native teardown is deferred until end of tick
        const auto id = read<std::uint64_t>(component + 0x80);
        if (!ids.insert(id).second) throw std::runtime_error("Duplicate live HouseCat ID");
        const auto entry = loaded.find(id);
        if (entry == loaded.end()) throw std::runtime_error("HouseCat data not loaded; retry on next ready tick");
        auto value = cat(base, id, entry->second);
        const auto parent = parents.find(std::to_string(id));
        value["parents"] = parent == parents.end() ? json(nullptr) : json{
            {"parent_a", parent->second->at("parent_a")}, {"parent_b", parent->second->at("parent_b")}, {"source", "live_cat_manager"}};
        const auto room = read<std::uintptr_t>(component + 0xe8);
        if (room && read<std::uintptr_t>(room) != base + target::vtable::FurnitureGrid && read<std::uintptr_t>(room) != base + target::vtable::ButchBox &&
            read<std::uintptr_t>(room) != base + target::vtable::HousePipe) throw std::runtime_error("HouseCat room type mismatch");
        value["room_id"] = room ? json(text(room + 0x40)) : json(nullptr);
        value["location_kind"] = room ? "room" : "outside_or_unassigned";
        value["stray"] = !room && (value.at("flags_raw").get<std::uint64_t>() & 1) == 0;
        value["native_resident_history"] = (value.at("flags_raw").get<std::uint64_t>() & 1) != 0;
        if (value.at("room_id") == "HousePipe") value["location_kind"] = "pending_delivery";
        value["in_adventure_box"] = value.at("room_id") == "AdventureBox";
        using ExpeditionQuery = bool (__fastcall*)(void*, void*);
        value["expedition_eligible"] = adventure_box ? json(reinterpret_cast<ExpeditionQuery>(base + target::rva::expedition_eligible)(
            reinterpret_cast<void*>(adventure_box), reinterpret_cast<void*>(component))) : json(nullptr);
        value["expedition_eligibility_source"] = "native ButchBox predicate B3840; individual eligibility, box capacity handled separately";
        const auto death = read<std::int64_t>(entry->second + 0xc40);
        value["lifecycle"]["age_days"] = (death < 0 ? read<std::int64_t>(director + 0x580) : death) -
            read<std::int64_t>(entry->second + 0xc38);
        value["house_alive_raw"] = read<std::uint8_t>(entry->second + 0x7ac) == 0;
        cats.push_back(std::move(value));
    }
    json recipients_now=json::object();
    const auto progress=read<std::uintptr_t>(director+0x5a8);
    if(progress)for(const auto& npc:recipients){
        const auto row=progress+0x48+npc.index*0x78;
        const RecipientGates gates={read<std::uint8_t>(row+0x48),read<std::uint8_t>(row+0x50),read<std::uint8_t>(row+0x51)};
        auto value=recipient_observation(npc,gates,cats);
        // NPCMapDrawer formats the current count at 283F09 before "/".
        // Do not estimate the denominator from the previous reward tier.
        const int donated=read<std::int32_t>(row+0x40);
        if(donated>=0&&donated<=100000&&value.at("accepting").is_boolean())
            value["progress"]=donated;
        recipients_now[npc.name]=std::move(value);
    }
    const auto& pair_inputs = native_pair_inputs(base, manager, house, cats, lineage,
        {{"save_id", text(director + 0x548)}, {"day", read<std::int64_t>(director + 0x580)}}, loaded);
    for (auto& value : cats) {
        const auto& inputs = pair_inputs.at("values").at(value.at("id").get<std::string>());
        value["compatibility"] = inputs.at("compatibility");
        value["native_pair_kinship"] = inputs.at("native_pair_kinship");
    }
    (void)pedigree(manager); // Include any memoized coefficients filled by the native queries.
    const auto furniture_manager = read<std::uintptr_t>(director + 0x5a0);
    const auto furniture_count = read<std::uint32_t>(furniture_manager + 0x3c);
    const auto furniture_items = read<std::uintptr_t>(furniture_manager + 0x40);
    if (furniture_count > 100000) throw std::runtime_error("Invalid live furniture count");
    std::map<std::string, json> placed;
    for (auto& item : pieces) {
        const auto id = item.at("instance_id").get<std::string>();
        if (!placed.emplace(id, std::move(item)).second) throw std::runtime_error("Duplicate placed furniture ID");
    }
    pieces = json::array();
    for (std::uint32_t i = 0; i < furniture_count; ++i) {
        auto value = furniture_record(read<std::uintptr_t>(furniture_items + i * 8));
        const auto found = placed.find(value.at("instance_id").get<std::string>());
        if (found != placed.end()) value = found->second;
        pieces.push_back(std::move(value));
    }
    double appeal = 0.0, food_capacity = 100.0;
    for (auto& room : rooms) {
        appeal += room.at("base_attributes").at("Appeal").get<double>();
        food_capacity += room.at("base_attributes").at("FoodStorage").get<double>();
        room["furniture_instance_ids"] = json::array();
        for (const auto& item : pieces) if (item.at("room_id") == room.at("id")) room["furniture_instance_ids"].push_back(item.at("instance_id"));
        room["cat_ids"] = json::array();
        for (const auto& item : cats) if (item.at("room_id") == room.at("id")) room["cat_ids"].push_back(item.at("id"));
    }
    json strays = json::array(), inventory = json::array();
    for (const auto& value : cats) if (value.at("stray") == true) strays.push_back(value.at("id"));
    for (const auto& value : pieces) if (value.at("room_id") == "") inventory.push_back(value.at("instance_id"));
    const auto scene_count=cats.size();
    json result={{"schema_version", 1}, {"snapshot_kind", "live_house_partial"}, {"game_build_id", baseline_steam_build},
        {"source", {{"kind", "game_thread_memory"}, {"live_memory", true}, {"game_thread_id", GetCurrentThreadId()},
            {"process_id", GetCurrentProcessId()}, {"executable_sha256", baseline_sha256}, {"native_cache_refresh", true}}},
        {"save_id", text(director + 0x548)},
        {"day", read<std::int64_t>(director + 0x580)},
        {"house_type",text(furniture_manager+0x48)},
        {"food", read<std::int32_t>(furniture_manager + 0xb0)}, {"coins", read<std::int32_t>(furniture_manager + 0xb4)},
        {"food_capacity", food_capacity}, {"global_appeal", appeal}, {"save_on_quit_observation", save_on_quit_observation(base, director)},
        {"npc_observations",std::move(recipients_now)}, {"native_breeding_inputs", pair_inputs.at("metadata")},
        {"native_initial_active_pool",native_initial_active_pool(base,director)},
        {"scene_cat_count", scene_count}, {"complete", false}, {"planning_ready", false},
        {"stray_cat_ids", strays}, {"inventory_furniture_instance_ids", inventory}, {"auxiliary_locations", auxiliary},
        {"stray_classification_source", "outside location and native resident-history flag; HousePipe is pending delivery"},
        {"validation_limits", {"Stray classification follows native location/ownership paths; operation acceptance evidence is recorded separately in M1_PROGRESS.md.",
            "Unknown founders remain unconfirmed; native stored coefficients follow the game model, not proven biological relatedness.",
            "Raw grid cell codes and effect expressions are preserved; native placement execution is not part of M0."}},
        {"pedigree_metadata", lineage.at("metadata")},
        {"game_writes", false}, {"missing_fields", {"catalog_annotations", "user_protection"}}};
    result["cats"]=std::move(cats);
    result["rooms"]=std::move(rooms);
    result["furniture"]=std::move(pieces);
    result["pedigree"]=lineage.at("nodes");
    result["pedigree_pair_coefficients_raw"]=lineage.at("pair_coefficients_raw");
    result["pedigree_membership_ids_raw"]=lineage.at("membership_ids_raw");
    return result;
}

bool verify_test_food_layout(std::uintptr_t base) {
    if(std::string_view(baseline_steam_build)!="27561992"||
       std::string_view(baseline_sha256)!="75fd129bd50cb7fc056530032f8846166795baed48b3a0a745fc3e1ddb230428")return false;
    // House purchase, night clamp, capacity prologue and +100 return.
    const auto matches=[&](std::uintptr_t rva,std::initializer_list<unsigned char> bytes) {
        for(const auto byte:bytes)if(read<unsigned char>(base+rva++)!=byte)return false;
        return true;
    };
    return matches(0x7b6204,{0x48,0x8b,0x15,0xb5,0xfa,0xc5,0x0,0x1,0x8a,0xb0,0x0,0x0,0x0}) &&
        matches(0x1f2978,{0xe8,0x33,0xa3,0xff,0xff,0x48,0x8b,0x15,0x3c,0x33,0x22,0x1,0x8b,0x8a,0xb0,0x0,0x0,0x0,0x3b,0xc8,0xf,0x4c,0xc1,0x89,0x82,0xb0,0x0,0x0,0x0}) &&
        matches(0x1eccb0,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x83,0xec,0x70}) &&
        matches(0x1eccd6,{0x48,0x8b,0x41,0x18,0x48,0x8b,0x58,0x08,0xba,0xef,0x03,0x00,0x00}) &&
        matches(0x1ecea6,{0x8d,0x46,0x64});
}

void refill_test_food(std::uintptr_t base,std::uintptr_t house,std::int64_t day,int before,int target_food) {
    if(!house||read<std::uint8_t>(house+0x4b0)||before<0||target_food<=before||!verify_test_food_layout(base))
        throw std::runtime_error("Test food layout or House changed");
    const auto director=read<std::uintptr_t>(base+target::rva::director_slot);
    const auto inventory=read<std::uintptr_t>(director+0x5a0);
    const auto check=[&] {
        if(!inventory||read<std::uintptr_t>(base+target::rva::director_slot)!=director||
           text(director+0x548)!=test_food_save||read<std::int64_t>(director+0x580)!=day||
           read<std::uintptr_t>(director+0x5a0)!=inventory||read<std::uintptr_t>(base+0x1415cc0)!=inventory)
            throw std::runtime_error("Test food inventory identity mismatch");
    };
    check();
    using Capacity=int(*)(std::uintptr_t);
    // 1eccd6 follows Component -> Entity -> Scene. MewUI returns the Scene.
    const auto receiver=house_component(base,house);
    if(reinterpret_cast<Capacity>(base+0x1eccb0)(receiver)!=target_food)
        throw std::runtime_error("Native and observed food capacity differ");
    check();
    // The shop adds inline. Only change the same live 32-bit field if still
    // equal to the observation. No shop transaction, save request or file edit.
    auto* stock=reinterpret_cast<volatile LONG*>(inventory+0xb0);
    if(InterlockedCompareExchange(stock,target_food,before)!=before)
        throw std::runtime_error("Food changed before refill");
}

bool verify_management_layout(std::uintptr_t base) {
    for (const auto* signatures : {&target::native_management_checks, &target::native_save_checks})
    for (const auto& [rva, expected] : *signatures)
        for (std::size_t i = 0; i < expected.size(); ++i)
            if (read<std::uint8_t>(base + rva + i) != expected[i]) return false;
    return true;
}

bool verify_birth_observation_layout(std::uintptr_t base) {
    for (const auto& [rva, expected] : target::native_observation_checks)
        for (std::size_t i = 0; i < expected.size(); ++i)
            if (read<std::uint8_t>(base + rva + i) != expected[i])
                throw std::runtime_error("Night instruction mismatch at RVA " + std::to_string(rva + i));
    if (!room_effects_query_matches(base))
        throw std::runtime_error("Night room vtable does not resolve to the verified effect query");
    return true;
}

std::string read_active_save_id(std::uintptr_t base) {
    const auto director = read<std::uintptr_t>(base + target::rva::director_slot);
    if (!director) return {};
    return text(director + 0x548);
}

std::vector<std::string> read_birth_candidate_ids(std::uintptr_t begin, std::uintptr_t end) {
    if (end < begin || (end - begin) % 8 || (end - begin) / 8 > 100000)
        throw std::runtime_error("Invalid native birth candidate buffer");
    std::vector<std::string> ids;
    std::set<std::uint64_t> seen;
    for (auto cursor = begin; cursor < end; cursor += 8) {
        const auto row = read<std::uintptr_t>(cursor);
        const auto data = read<std::uintptr_t>(row);
        const auto id = read<std::uint64_t>(data + 0xc48);
        if (!id || !seen.insert(id).second) throw std::runtime_error("Duplicate/unassigned native birth identity");
        ids.push_back(std::to_string(id));
    }
    return ids;
}

nlohmann::json read_quota_sample(std::uintptr_t base,std::uintptr_t list,bool uncapped,
    const std::map<std::uintptr_t,nlohmann::json>& inputs) {
    // RBP-78 holds the rejection list, RBP-30 the HouseCat collection
    // handle and RBP+2D0 the vector of birth events on build 27561992.
    const auto group=read<std::uintptr_t>(list+0x48);
    const auto population=group?read<unsigned>(group+12):0u;
    const auto count=read<unsigned>(list+4);
    if(count>100000||population>100000||uncapped!=(count==0))throw std::runtime_error("Invalid quota list");
    auto begin=read<std::uintptr_t>(list+8),end=begin+8ull*count;
    std::vector<std::uintptr_t> rows;
    if(uncapped) {
        const auto events=read<std::uintptr_t>(list+0x348),last=read<std::uintptr_t>(list+0x350);
        if(last<events||(last-events)%0x38||(last-events)/0x38>100000)throw std::runtime_error("Invalid event vector");
        for(auto e=events;e<last;e+=0x38) {
            const auto first=read<std::uintptr_t>(e+0x18),stop=read<std::uintptr_t>(e+0x20);
            if(stop<first||(stop-first)%0x18||(stop-first)/0x18>100000-rows.size())throw std::runtime_error("Invalid kitten rows");
            for(auto row=first;row<stop;row+=0x18)rows.push_back(row);
        }
        begin=reinterpret_cast<std::uintptr_t>(rows.data());end=begin+8*rows.size();
    }
    auto sample=read_birth_candidate_sample(base,begin,end,read_birth_candidate_ids(begin,end),&inputs);
    sample.erase("native_sorted_ids");
    sample["stage"]=uncapped?"uncapped birth events":"shuffled population quota";
    sample["uncapped"]=uncapped;
    sample["native_residents"]=population;
    sample["house_type"]=text(read<std::uintptr_t>(base+0x1415cc0)+0x48);
    return sample;
}

nlohmann::json read_birth_candidate_sample(std::uintptr_t base, std::uintptr_t begin,
    std::uintptr_t end, const std::vector<std::string>& shuffled_ids,
    const std::map<std::uintptr_t,nlohmann::json>* generation_inputs) {
    const auto sorted_ids = read_birth_candidate_ids(begin, end);
    if (std::set<std::string>(sorted_ids.begin(), sorted_ids.end()) !=
        std::set<std::string>(shuffled_ids.begin(), shuffled_ids.end()) || sorted_ids.size() != shuffled_ids.size())
        throw std::runtime_error("Native sort changed the candidate sample");
    const auto director = read<std::uintptr_t>(base + target::rva::director_slot);
    const auto lineage = pedigree(read<std::uintptr_t>(director + 0x598));
    std::map<std::string, const json*> parents;
    for (const auto& node : lineage.at("nodes")) parents.emplace(node.at("id").get<std::string>(), &node);
    json candidates = json::array(), rooms = json::array();unsigned observed_inputs=0;
    std::set<std::string> room_ids;
    for (auto cursor = begin; cursor < end; cursor += 8) {
        const auto row = read<std::uintptr_t>(cursor), data = read<std::uintptr_t>(row);
        const auto area = read<std::uintptr_t>(row + 8);
        if (read<std::uintptr_t>(area) != base + target::vtable::FurnitureGrid)
            throw std::runtime_error("Candidate room is not a verified FurnitureGrid");
        const auto room_id = text(area + 0x40), id = std::to_string(read<std::uint64_t>(data + 0xc48));
        if (room_ids.insert(room_id).second) {
            using Query = void* (__fastcall*)(void*);
            reinterpret_cast<Query>(base + target::rva::refresh_room_effects)(reinterpret_cast<void*>(area));
            const auto entries = effects(area + 0x140);
            double remove_limit = 0.;
            for (const auto& entry : entries) if (entry.at("id") == "RemoveKittenLimit") {
                remove_limit = entry.at("value").get<double>();break;
            }
            rooms.push_back({{"id", room_id}, {"exemption", remove_limit != 0. ? "exempt" : "limited"},
                {"remove_kitten_limit_value", remove_limit},
                {"evidence", "native FurnitureGrid effects at verified kitten quota observation"}, {"effects", entries}});
        }
        std::string event_id = "candidate:" + id;
        json parentage = nullptr;
        if (const auto found = parents.find(id); found != parents.end()) {
            parentage = {{"parent_a", found->second->at("parent_a")}, {"parent_b", found->second->at("parent_b")}};
            event_id = parentage.dump();
        }
        auto genetic_output=genetic_cat(base,data);
        const auto& parts=genetic_output.at("physical_parts");
        const auto& active=genetic_output.at("active_skill_slots");
        json passive=json::array();
        for(const auto& value:genetic_output.at("passive_slots"))passive.push_back(value.at("id"));
        candidates.push_back({{"id", id}, {"room_id", room_id}, {"event_id", event_id}, {"parents", parentage},
            {"base_stats", read<Stats>(data + 0x6f0)}, {"target_traits", {{"physical_parts", parts},
                {"active_skill_slots", active}, {"passive_ids", passive}}}});
        candidates.back()["native_genetic_output"]=std::move(genetic_output);
        if(generation_inputs&&generation_inputs->contains(data)) {
            candidates.back()["native_generation_inputs"]=generation_inputs->at(data);++observed_inputs;
        } else candidates.back()["native_generation_inputs"]=nullptr;
    }
    return {{"schema_version", 1}, {"complete_candidate_sample", true}, {"game_build_id", baseline_steam_build},
        {"executable_sha256", baseline_sha256}, {"save_id", text(director + 0x548)},
        {"day", read<std::int64_t>(director + 0x580)}, {"process_id", GetCurrentProcessId()},
        {"stage", "native sorted candidates before pruning"}, {"post_shuffle_ids", shuffled_ids},
        {"native_sorted_ids", sorted_ids}, {"candidates", candidates}, {"rooms", rooms},
        {"generation_input_observation",{{"recorded_candidates",observed_inputs},{"candidate_count",candidates.size()},
            {"complete",generation_inputs&&observed_inputs==candidates.size()}}},
        {"observer_changed_gameplay", false}, {"native_cache_refresh", true}};
}

nlohmann::json read_birth_generation_inputs(std::uintptr_t base,std::uintptr_t parent_a,std::uintptr_t parent_b,
    double native_coi,std::uintptr_t effect_vector) {
    if(!std::isfinite(native_coi)||native_coi<0.||native_coi>1.)throw std::runtime_error("Invalid observed native birth COI");
    return {{"schema_version",1},{"observation_kind","native_genetic_function_inputs"},{"stage","immediately before AD400"},
        {"parent_a",genetic_cat(base,parent_a,true)},{"parent_b",genetic_cat(base,parent_b,true)},
        {"offspring_native_coi",native_coi},{"effects",effect_vector?effects(effect_vector):json::array()},
        {"native_inheritance_rules",native_inheritance_rules(base,effect_vector)},
        {"complete_house_snapshot",false},{"changes_gameplay",false}};
}

nlohmann::json read_birth_skill_vector(std::uintptr_t vector) {
    const auto header=read<std::array<std::uintptr_t,3>>(vector);
    if(header[1]<header[0]||header[2]<header[1]||(header[1]-header[0])%32||
        (header[2]-header[0])%32||(header[2]-header[0])/32>4096)
        throw std::runtime_error("Invalid observed native skill pool");
    json result=json::array();
    for(auto at=header[0];at<header[1];at+=32) {
        auto id=text(at);
        if(id.size()>256)throw std::runtime_error("Observed skill ID exceeds budget");
        result.push_back(std::move(id));
    }
    return result;
}
nlohmann::json read_birth_active_slots(std::uintptr_t data) {
    json result=json::array();
    for(unsigned i=0;i<4;++i)result.push_back(text(data+0x810+32*i));
    return result;
}
std::vector<std::string> read_birth_passive_ids(std::uintptr_t data) {
    return {text(data+0x910), text(data+0x938)};
}
std::string read_birth_skill_id(std::uintptr_t native_string) {
    return text(native_string);
}
nlohmann::json apply_birth_target_mutations(std::uintptr_t base, std::uintptr_t child,
    std::uintptr_t parent_a, std::uintptr_t parent_b, const RuleSet& rules) {
    const auto first=genetic_parts(base,parent_a),second=genetic_parts(base,parent_b),original=genetic_parts(base,child);
    std::vector<std::pair<std::uintptr_t,std::uint32_t>> writes;
    json changes=json::array();
    for (unsigned slot=0;slot<slot_names.size();++slot) {
        auto donors=beta_parental_mutation_ids(first,second,slot,rules.target_mutation_ids[slot]);
        if (donors.empty()) continue;
        const auto start=beta_first_side[slot],end=start+(beta_bilateral_slot(slot)?2u:1u);
        std::set<std::uint32_t> original_ids;
        bool eligible=true;
        for (unsigned side=start;side<end;++side) {
            const auto& part=original.at(side);
            if (!part.value("native_index_enabled",true) || part.at("birth_defect")==true) {
                eligible=false;break;
            }
            original_ids.insert(part.at("part_id").get<std::uint32_t>());
        }
        if (!eligible) continue;
        std::erase_if(donors,[&](std::uint32_t id) {
            for (unsigned side=start;side<end;++side)
                if (native_part_definition_type(base,original.at(side).at("native_kind_code").get<std::uint32_t>(),id)==0)
                    return true;
            return false;
        });
        if (donors.empty()) continue;
        const auto selected=beta_protected_mutation_id(donors,original_ids);
        for (unsigned index=start;index<end;++index) {
            const auto& previous=original.at(index);
            if (previous.at("part_id")==selected) continue;
            const auto offset=index==0?0x78u:0x90u+(index-1)*0x54u;
            writes.emplace_back(child+offset,selected);
            changes.push_back({{"slot",previous.at("slot")},{"original_id",previous.at("part_id")},{"preferred_id",selected}});
            if (index==0) {
                // AD400 mirrors the fur ID into CatPart +8. Keep overrides
                // already left by the native post-inheritance path.
                const auto old_fur=previous.at("part_id").get<std::uint32_t>();
                for (unsigned part=0;part<14;++part) {
                    const auto mirror=child+0x94u+part*0x54u;
                    if (read<std::uint32_t>(mirror)==old_fur) writes.emplace_back(mirror,selected);
                }
            }
        }
    }
    // Commit only after queries and observation allocation succeed. The native
    // appearance refresh immediately after this uses the finalized indices.
    for (const auto& [address,id] : writes) *reinterpret_cast<std::uint32_t*>(address)=id;
    return changes;
}

void apply_furniture_action(std::uintptr_t base,std::uintptr_t house,const json& current,const json& action) {
    using namespace furniture_native;
    const auto api=furniture_native::bind(base,baseline_steam_build,baseline_sha256);
    const auto list=read<Address>(house+0x18);
    const auto count=read<unsigned>(list+4);
    if(count>read<unsigned>(list)||count>100000)throw std::runtime_error("Invalid native furniture scene");
    const auto data=read<Address>(list+8);
    Address grid=0;
    std::vector<Address> placed;
    const auto room=action.at("room_id").get<std::string>();
    for(unsigned i=0;i<count;++i) {
        const auto ptr=read<Address>(data+8*i);
        if(!ptr)continue;
        const auto type=read<Address>(ptr);
        if(type==api.piece_table&&read<Address>(ptr+0x318))placed.push_back(ptr);
        if(type==api.grid_table&&text(ptr+0x40)==room) {
            if(grid)throw std::runtime_error("Duplicate placement room");
            grid=ptr;
        }
    }
    for(const auto& item:current.at("furniture"))if(item.at("instance_id")==action.at("subject_id")) {
        const auto type=item.at("type_id").get<std::string>();
        const auto id=item.at("instance_id").get<std::string>();
        const auto instance=std::stoull(id);
        if(std::to_string(instance)!=id)throw std::runtime_error("Noncanonical furniture ID");
        const Step step{instance,type,room,action.at("xy").get<XY>(),
            item.at("placement_rules").at("collision_cells_raw").get<Shape>(),action.at("kind")=="StoreFurniture"};
        furniture_native::apply(api,house,grid,placed,step);
        return;
    }
    throw std::runtime_error("Missing furniture");
}

namespace {
using Bounds=std::array<double,4>;
using Position=std::array<double,2>;
struct PoolScene {
    Bounds box{};
    std::uintptr_t adventure_box=0;
    std::map<std::string,Bounds> rooms;
    std::map<std::string,std::uintptr_t> grids;
    std::map<std::string,std::uintptr_t> cats;
};
PoolScene pool_scene(std::uintptr_t base,std::uintptr_t house) {
    PoolScene scene;
    if(read<std::uint8_t>(house+0x4b0))throw std::runtime_error("House teardown");
    const auto list=read<std::uintptr_t>(house+0x18);
    const auto count=read<std::uint32_t>(list+4);
    const auto data=read<std::uintptr_t>(list+8);
    if(count>read<std::uint32_t>(list)||count>100000)throw std::runtime_error("Invalid component count");
    bool found=false;
    for(unsigned i=0;i<count;++i) {
        const auto object=read<std::uintptr_t>(data+i*8);
        if(!object)continue;
        const auto type=read<std::uintptr_t>(object);
        if(type==base+target::vtable::HouseCat&&read<std::uint8_t>(object+0x88)) {
            if(!scene.cats.emplace(std::to_string(read<std::uint64_t>(object+0x80)),object).second)
                throw std::runtime_error("Duplicate HouseCat");
        }
        const bool box=type==base+target::vtable::ButchBox;
        if(!box&&type!=base+target::vtable::FurnitureGrid)continue;
        const auto query=read<std::uintptr_t>(type+0xe0);
        if(query!=base+(box?target::rva::adventure_box_bounds:target::rva::room_bounds))
            throw std::runtime_error("Unexpected room bounds function");
        Bounds b{};
        using Query=Bounds* (__fastcall*)(std::uintptr_t,Bounds*);
        if(reinterpret_cast<Query>(query)(object,&b)!=&b||
           !std::all_of(b.begin(),b.end(),[](double x){return std::isfinite(x)&&std::abs(x)<10000.;})||
           b[0]>=b[1]||b[2]>=b[3])throw std::runtime_error("Invalid room bounds");
        const auto id=text(object+0x40);
        if(box) {
            if(found||id!="AdventureBox")throw std::runtime_error("Ambiguous box");
            scene.box=b;scene.adventure_box=object;found=true;
        } else {
            if(!scene.rooms.emplace(id,b).second)throw std::runtime_error("Duplicate room");
            scene.grids.emplace(id,object);
        }
    }
    if(!found||scene.rooms.empty())throw std::runtime_error("Missing expedition geometry");
    return scene;
}
Position cat_center(std::uintptr_t subject) {
    // The point tested by the native box at B3555..B35B0.
    const auto transform=read<std::uintptr_t>(subject+0x40);
    const auto body=read<std::uintptr_t>(subject+0x100);
    auto pos=read<Position>(transform+0x80);
    const auto scale=read<Position>(transform+0x98),offset=read<Position>(body+0xc8);
    for(size_t i=0;i<2;++i) {
        pos[i]+=scale[i]*offset[i];
        if(!std::isfinite(pos[i])||std::abs(pos[i])>10000.)throw std::runtime_error("Invalid cat position");
    }
    return pos;
}
}
// HouseCatClickManager resolves an entity component and passes it to the
// drawer. Only use pointers from this ready tick, never a client-supplied address.
void house_card(std::uintptr_t base,std::uintptr_t house,const json& candidate,std::int64_t day,bool boxed,CardAction action) {
    const auto director=read<std::uintptr_t>(base+target::rva::director_slot);
    if(text(director+0x548)!=test_food_save||read<std::int64_t>(director+0x580)!=day)
        throw std::runtime_error("No matching house");
    const auto scene=pool_scene(base,house);
    const auto& id=candidate.at("id").get_ref<const std::string&>();
    const auto subject=scene.cats.at(id);
    const auto key=read<std::uint64_t>(subject+0x80);
    const auto data=loaded_cats(read<std::uintptr_t>(director+0x598)).at(key);
    if(read<std::uint64_t>(data+0xc48)!=key||read<std::uint8_t>(data+0x7ac)!=0||
       std::to_string(read<std::uint64_t>(data))!=candidate.at("native_id64").get<std::string>()||
       read<std::uintptr_t>(subject+0xe8)!=(boxed?scene.adventure_box:scene.grids.at(candidate.at("origin").get<std::string>())))
        throw std::runtime_error("Candidate changed");

    const auto list=read<std::uintptr_t>(house+0x18);
    const auto count=read<std::uint32_t>(list+4);
    const auto ptrs=read<std::uintptr_t>(list+8);
    if(count>read<std::uint32_t>(list)||count>100000)throw std::runtime_error("Invalid house components");
    std::uintptr_t manager=0,drawer=0;
    for(unsigned i=0;i<count;++i){
        const auto instance=read<std::uintptr_t>(ptrs+i*8);
        if(!instance)continue;
        const auto type=read<std::uintptr_t>(instance);
        if(type==base+target::vtable::HouseCatClickManager){
            if(manager)throw std::runtime_error("Ambiguous click manager");
            manager=instance;
        }
        if(type==base+target::vtable::CatStatsDrawer){
            if(drawer)throw std::runtime_error("Ambiguous house drawer");
            drawer=instance;
        }
    }
    if(!manager||!drawer||read<std::uintptr_t>(manager+0x38)||!read<std::uintptr_t>(drawer+0x38)||!read<std::uintptr_t>(drawer+0x60))
        throw std::runtime_error("House drawer unavailable or dragging");
    using Resolve=std::uintptr_t(__fastcall*)(std::uintptr_t);
    if(reinterpret_cast<Resolve>(base+target::rva::house_card_drawer)(manager)!=drawer)
        throw std::runtime_error("Drawer identity mismatch");
    const auto card=reinterpret_cast<Resolve>(base+target::rva::house_card_target)(subject);
    if(!card||read<std::uintptr_t>(card+0x18)!=read<std::uintptr_t>(subject+0x18))
        throw std::runtime_error("Card entity mismatch");
    using Open=void(__fastcall*)(std::uintptr_t,std::uintptr_t,bool);
    if(action==CardAction::Open)
        reinterpret_cast<Open>(base+target::rva::open_house_card)(drawer,card,true);
    if(read<std::uintptr_t>(drawer+target::offset::drawer_card_target)!=card)
        throw std::runtime_error("Drawer did not select the requested cat");
}

json expedition_geometry(std::uintptr_t base,std::uintptr_t house,bool inspect_box) {
    const auto scene=pool_scene(base,house);
    json positions=json::object(),boxed=json::object();
    for(const auto& [id,c]:scene.cats){
        positions[id]=cat_center(c);
        const auto room=read<std::uintptr_t>(c+0xe8);
        boxed[id]=room&&read<std::uintptr_t>(room)==base+target::vtable::ButchBox&&text(room+0x40)=="AdventureBox";
    }
    json result={{"box",scene.box},{"rooms",scene.rooms},{"centers",positions},{"boxed",boxed}};
    if(inspect_box)try{
        // Probe only. The four placement slots and the common room vector are
        // different structures. Neither its allocator capacity nor size is a slot limit.
        const auto box=scene.adventure_box,vt=read<std::uintptr_t>(box);
        if(vt!=base+target::vtable::ButchBox||read<std::uintptr_t>(vt+0xf8)!=base+0xb3940||
           read<std::uintptr_t>(vt+0x100)!=base+0xb45a0)
            throw std::runtime_error("Unexpected ButchBox callbacks");
        const auto count=read<unsigned>(box+0x6c);
        const auto members=read<std::uintptr_t>(box+0x70),slots=read<std::uintptr_t>(box+0x100);
        if(!slots||count>4||count>read<unsigned>(box+0x68)||(count&&!members))
            throw std::runtime_error("Invalid ButchBox storage");
        std::map<std::uintptr_t,std::string> known;
        for(const auto& [id,ptr]:scene.cats)known.emplace(ptr,id);
        json entries=json::array(),roster=json::array();
        for(unsigned i=0;i<4;++i){
            const auto ptr=read<std::uintptr_t>(slots+8*i);
            entries.push_back(ptr?json(known.at(ptr)):json(nullptr));
        }
        for(unsigned i=0;i<count;++i)roster.push_back(known.at(read<std::uintptr_t>(members+8*i)));
        result["expedition_box"]=observe_box_membership(entries,roster,boxed,read<std::uint8_t>(box+0xf0)!=0);
    }catch(const std::exception& e){
        result["expedition_box"]={{"consistent",false},{"transfer_enabled",false},{"error",e.what()}};
    }
    return result;
}

json observe_transfer(std::uintptr_t base,std::uintptr_t house,const json& published,
        const std::string& target_id,bool readback) {
    const auto director=read<std::uintptr_t>(base+target::rva::director_slot);
    if(published.at("complete")!=true||published.at("save_id")!=test_food_save||
       text(director+0x548)!=test_food_save||read<std::int64_t>(director+0x580)!=published.at("day")||
       published.at("collection").at("ready")!=true||published.at("runtime_task_tracking").at("ready")!=true)
        throw std::runtime_error("Refresh house before selection");
    const auto scene=pool_scene(base,house);
    const auto loaded=loaded_cats(read<std::uintptr_t>(director+0x598));
    json result={{"transfer_projection",true},{"cats",json::array()},{"rooms",json::array()}};
    for(auto k:{"source","game_build_id","day","save_id","house_scene_ready","runtime_task_tracking","collection"})
        result[k]=published.at(k);
    for(const auto& [id,_]:scene.grids)result["rooms"].push_back({{"id",id}});
    if(scene.cats.size()!=published.at("cats").size()||!scene.cats.contains(target_id))
        throw std::runtime_error("Changed residents");
    for(const auto& previous:published.at("cats")){
        const auto id=previous.at("id").get<std::string>();
        const auto component=scene.cats.at(id);
        const auto key=read<std::uint64_t>(component+0x80);
        const auto data=loaded.at(key);
        const auto flags=read<std::uint64_t>(data+0xbf8);
        const bool alive=read<std::uint8_t>(data+0x7ac)==0;
        if(read<std::uint64_t>(data+0xc48)!=key||previous.at("native_id64")!=std::to_string(read<std::uint64_t>(data))||
           previous.at("alive")!=alive||previous.at("native_resident_history")!=bool(flags&1))
            throw std::runtime_error("Resident identity or liveness changed");
        const auto room=read<std::uintptr_t>(component+0xe8);
        const auto vt=room?read<std::uintptr_t>(room):0;
        if(room&&vt!=base+target::vtable::FurnitureGrid&&vt!=base+target::vtable::ButchBox&&vt!=base+target::vtable::HousePipe)
            throw std::runtime_error("Unexpected residence");
        const auto where=room?json(text(room+0x40)):json(nullptr);
        json c={{"id",id},{"native_id64",previous.at("native_id64")},{"alive",alive},{"room_id",where},
            {"native_resident_history",bool(flags&1)},{"stray",!room&&!(flags&1)},{"in_adventure_box",room==scene.adventure_box},
            {"location_kind",!room?"outside_or_unassigned":where=="HousePipe"?"pending_delivery":"room"}};
        for(auto k:{"user_protected","locked","evolution_hold"})if(previous.contains(k))c[k]=previous.at(k);
        if(id==target_id&&!readback){
            auto facts=cat(base,key,data);
            for(auto k:{"physical_parts","active_skill_slots","passive_slots","disorder_slots","base_stats","injury_counts",
                        "is_kitten","injured","retired","breeding_eligible","equipment_slots"}){
                if(facts.at(k)!=previous.at(k))throw std::runtime_error("Candidate changed; refresh");
                c[k]=std::move(facts.at(k));
            }
            c["lifecycle"]=previous.at("lifecycle");
            c["birth_defects"]=previous.at("birth_defects");
            using Query=bool(__fastcall*)(void*,void*);
            c["expedition_eligible"]=reinterpret_cast<Query>(base+target::rva::expedition_eligible)(
                reinterpret_cast<void*>(scene.adventure_box),reinterpret_cast<void*>(component));
        }
        result["cats"].push_back(std::move(c));
    }
    result["expedition_box"]=expedition_geometry(base,house,true).at("expedition_box");
    result["expedition_box"]["transfer_enabled"]=true;
    result["save_on_quit_observation"]=read_save_on_quit_observation(base);
    return result;
}

void transfer_pool_member(std::uintptr_t base,std::uintptr_t house,const json& member,bool returning,
        const std::function<void()>& before_write,bool box_transfer) {
    const auto scene=pool_scene(base,house);
    const auto origin=member.at("origin").get<std::string>();
    const auto id=member.at("id").get<std::string>();
    const auto subject=scene.cats.at(id),grid=scene.grids.at(origin);
    const auto previous=read<std::uintptr_t>(subject+0xe8);
    if(origin=="Floor1_Small"||previous!=(returning?(box_transfer?scene.adventure_box:0):grid)||
       read<std::uintptr_t>(base+target::vtable::FurnitureGrid+0x100)!=base+target::rva::grid_detach_callback)
        throw std::runtime_error("Expedition origin or grid callback changed");
    using Controller=std::uintptr_t (__fastcall*)(std::uintptr_t);
    const auto controller=reinterpret_cast<Controller>(base+target::rva::cat_drag_controller)(subject);
    if(!controller||read<std::uintptr_t>(controller+0x38))throw std::runtime_error("Release dragged cat first");
    const bool entering=box_transfer&&!returning;
    if(box_transfer){
        const auto state=expedition_geometry(base,house,true).at("expedition_box");
        if(state.at("consistent")!=true||(entering&&(state.at("free")==0||state.at("gate_f0")!=true)))
            throw std::runtime_error("Box unavailable before transfer");
    }
    const auto point=entering?Position{(scene.box[0]+scene.box[1])/2,(scene.box[2]+scene.box[3])/2}:
        member.at(returning?"center":"stage").get<Position>();
    auto inside=[&](const Bounds& b){return point[0]>=b[0]&&point[0]<=b[1]&&point[1]>=b[2]&&point[1]<=b[3];};
    if(!std::isfinite(point[0])||!std::isfinite(point[1])||inside(scene.box)!=entering||
       (returning&&!inside(scene.rooms.at(origin)))||
       (!returning&&!entering&&(point[0]>scene.box[0]-.5||point[0]<scene.box[0]-6.||point[1]<0.||point[1]>6.||
           std::any_of(scene.rooms.begin(),scene.rooms.end(),[&](const auto& item){return inside(item.second);}))))
        throw std::runtime_error("Unsafe expedition destination");
    const auto transform=read<std::uintptr_t>(subject+0x40);
    const auto start=read<Position>(transform+0x80),center=cat_center(subject);
    Position end{start[0]+point[0]-center[0],start[1]+point[1]-center[1]};
    auto present=[&] {
        const auto data=read<std::uintptr_t>(grid+0x70);
        const auto n=read<unsigned>(grid+0x6c);
        if(n>512||n>read<unsigned>(grid+0x68))throw std::runtime_error("Bad room membership");
        unsigned found=0;
        for(unsigned i=0;i<n;++i)found+=read<std::uintptr_t>(data+8*i)==subject;
        return found;
    };
    if(present()!=(returning?0u:1u))throw std::runtime_error("Inconsistent membership before transfer");
    using Transfer=void (__fastcall*)(std::uintptr_t,std::uintptr_t);
    before_write();
    if(!returning||box_transfer) {
        // 209D66: ordinary drag detaches from the grid, then clears HouseCat.room.
        // For explicit recall, the previous owner is the verified ButchBox.
        reinterpret_cast<Transfer>(base+target::rva::detach_room_cat)(previous,subject);
        if(present())throw std::runtime_error("Grid refused detachment");
        *reinterpret_cast<std::uintptr_t*>(subject+0xe8)=0;
    }
    // 209F50 writes both coordinates. Keep the original render layer.
    std::memcpy(reinterpret_cast<void*>(transform+0x80),end.data(),sizeof(end));
    if(entering){
        // Same room dispatcher as the natural B35B6 call. Only detached,
        // released cats inside the box reach this point. Do not call B3940 directly.
        reinterpret_cast<Transfer>(base+target::rva::accept_room_cat)(scene.adventure_box,subject);
        if(read<std::uintptr_t>(subject+0xe8)!=scene.adventure_box||present())
            throw std::runtime_error("Box did not confirm acceptance");
        return;
    }
    if(returning) {
        reinterpret_cast<Transfer>(base+target::rva::accept_room_cat)(grid,subject);
        if(!read<std::uintptr_t>(subject+0xe8)) {
            std::memcpy(reinterpret_cast<void*>(transform+0x80),start.data(),sizeof(start));
            throw std::runtime_error("Grid refused return");
        }
    }
    const auto after=cat_center(subject);
    if(read<std::uintptr_t>(subject+0xe8)!=(returning?grid:0)||present()!=(returning?1u:0u)||
       std::abs(after[0]-point[0])>1e-5||std::abs(after[1]-point[1])>1e-5)
        throw std::runtime_error("Transfer requires inspection");
}

void apply_live_house_action(std::uintptr_t base, std::uintptr_t house, const json& action) {
    if (read<std::uint8_t>(house + 0x4b0)) throw std::runtime_error("House is being destroyed");
    const auto kind = action.at("kind").get<std::string>();
    const auto id = action.at("subject_id").get<std::string>();
    const auto list = read<std::uintptr_t>(house + 0x18);
    const auto count = read<std::uint32_t>(list + 4);
    const auto data = read<std::uintptr_t>(list + 8);
    if (count > read<std::uint32_t>(list) || count > 100000) throw std::runtime_error("Invalid component list");
    std::uintptr_t subject{}, target{};
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto ptr = read<std::uintptr_t>(data + i * 8);
        if (!ptr) continue;
        const auto type = read<std::uintptr_t>(ptr);
        if (kind != "CleanPoop" && type == base + target::vtable::HouseCat && read<std::uint8_t>(ptr + 0x88) &&
            std::to_string(read<std::uint64_t>(ptr + 0x80)) == id) subject = ptr;
        if (type == base + target::vtable::FurniturePiece && kind == "CleanPoop") {
            const auto record = read<std::uintptr_t>(ptr + target::offset::furniture_record);
            if (record && std::to_string(read<std::uint64_t>(record)) == id && text(record + 8) == "poop" &&
                read<std::uintptr_t>(ptr + 0x48)) subject = ptr;
        }
        if (type == base + target::vtable::FurnitureGrid && action.contains("target_room") && text(ptr + 0x40) == action.at("target_room").get<std::string>()) target = ptr;
    }
    if (!subject) throw std::runtime_error("Native subject no longer available");
    using Unary = void (__fastcall*)(void*);
    if (kind == "CleanPoop") {
        reinterpret_cast<Unary>(base + target::rva::clean_poop)(reinterpret_cast<void*>(subject));
    } else if (kind == "TrashDeadCat"||kind=="DiscardLiveCat") {
        using Alive = bool (__fastcall*)(void*);
        const bool alive=reinterpret_cast<Alive>(base + target::rva::house_cat_alive)(reinterpret_cast<void*>(subject));
        if ((kind=="TrashDeadCat"&&alive)||(kind=="DiscardLiveCat"&&!alive))
            throw std::runtime_error("Native liveness changed; cleanup/disposition refused");
        reinterpret_cast<Unary>(base + target::rva::remove_cat)(reinterpret_cast<void*>(subject));
        // Native discard removes the resident without an NPC reward/progression call.
    } else if (kind == "MoveCat" || kind == "AcceptStray") {
        if (!target) throw std::runtime_error("Native target room no longer available");
        using Move = void (__fastcall*)(void*, void*);
        reinterpret_cast<Move>(base + target::rva::accept_room_cat)(reinterpret_cast<void*>(target), reinterpret_cast<void*>(subject));
        if (read<std::uintptr_t>(subject + 0xe8) != target) throw std::runtime_error("Native room acceptance rejected the move");
    } else throw std::runtime_error("Unsupported native management action");
}
}
