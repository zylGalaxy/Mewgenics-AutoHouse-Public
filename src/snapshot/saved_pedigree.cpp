#include "autohouse/saved_house.h"
#include "binary_reader.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <queue>
#include <set>
#include <vector>

namespace autohouse {
namespace {
using nlohmann::json;
constexpr std::uint64_t saved_table_marker = 0xfffffffffffffff5ULL;

// Independent bounded reader for the three tables observed in files.pedigree.
// Keep coefficient and membership semantics opaque until separately verified.
struct Table {
    std::vector<std::size_t> rows;
    std::uint64_t capacity{}, trailer{};
};
Table table(BinaryReader& input, std::size_t stride) {
    if (input.read<std::uint64_t>() != saved_table_marker)
        throw std::runtime_error("Unsupported saved pedigree table marker");
    const auto count = input.read<std::uint64_t>();
    const auto capacity = input.read<std::uint64_t>();
    if (capacity > 1000000 || count > capacity)
        throw std::runtime_error("Invalid saved pedigree table size");
    const auto controls = input.position;
    input.skip(static_cast<std::size_t>(capacity) + 17);
    const auto data = input.position;
    input.skip(static_cast<std::size_t>(capacity) * stride);
    const auto trailer = input.read<std::uint64_t>();
    if (input.bytes[controls + static_cast<std::size_t>(capacity)] != 0xff)
        throw std::runtime_error("Invalid saved pedigree control sentinel");
    Table result{{}, capacity, trailer};
    for (std::size_t i = 0; i < capacity; ++i)
        if (input.bytes[controls + i] < 128) result.rows.push_back(data + i * stride);
    if (result.rows.size() != count)
        throw std::runtime_error("Saved pedigree occupied count differs from header");
    return result;
}
double coefficient(BinaryReader& input) {
    const auto value = input.read<double>();
    if (!std::isfinite(value)) throw std::runtime_error("Nonfinite saved pedigree coefficient");
    return value;
}
json parent(std::int64_t id) {
    return id > 0 ? json(std::to_string(id)) : json(nullptr);
}
}

nlohmann::json decode_saved_pedigree(std::span<const std::uint8_t> blob) {
    BinaryReader input(blob);
    const auto nodes_table = table(input, 32);
    const auto pairs_table = table(input, 24);
    const auto membership_table = table(input, 8);
    if (input.position != blob.size()) throw std::runtime_error("Unexpected saved pedigree trailing bytes");

    // Numeric ordering also keeps 64-bit IDs exact in JSON string form.
    std::map<std::int64_t, json> nodes;
    std::map<std::int64_t, std::vector<std::int64_t>> children;
    std::map<std::int64_t, unsigned> incoming;
    for (const auto offset : nodes_table.rows) {
        BinaryReader row(blob, offset);
        const auto id = row.read<std::int64_t>();
        const auto a = row.read<std::int64_t>(), b = row.read<std::int64_t>();
        const auto value = coefficient(row);
        if (id <= 0 || id == a || id == b || nodes.contains(id))
            throw std::runtime_error("Invalid or duplicate saved pedigree identity");
        nodes.emplace(id, json{{"id", std::to_string(id)}, {"parent_a", parent(a)}, {"parent_b", parent(b)},
            {"parent_a_id_raw", std::to_string(a)}, {"parent_b_id_raw", std::to_string(b)},
            {"stored_coefficient_raw", value}, {"confirmed_founder", false}});
        incoming.try_emplace(id, 0);
        for (const auto p : {a, b}) if (p > 0) children[p].push_back(id);
    }
    std::set<std::int64_t> unresolved;
    for (const auto& [id, descendants] : children) {
        if (!nodes.contains(id)) { unresolved.insert(id); continue; }
        for (const auto descendant : descendants) ++incoming.at(descendant);
    }
    std::queue<std::int64_t> ready;
    for (const auto& [id, degree] : incoming) if (!degree) ready.push(id);
    std::size_t visited = 0;
    while (!ready.empty()) {
        const auto id = ready.front(); ready.pop(); ++visited;
        const auto descendants = children.find(id);
        if (descendants != children.end())
            for (const auto child : descendants->second) if (--incoming.at(child) == 0) ready.push(child);
    }
    if (visited != nodes.size()) throw std::runtime_error("Cyclic saved pedigree");

    json pedigree = json::array(), pairs = json::array(), membership = json::array();
    for (auto& [id, node] : nodes) pedigree.push_back(std::move(node));
    std::set<std::pair<std::int64_t, std::int64_t>> pair_keys;
    std::size_t nonpositive_pairs = 0;
    for (const auto offset : pairs_table.rows) {
        BinaryReader row(blob, offset);
        const auto a = row.read<std::int64_t>(), b = row.read<std::int64_t>();
        const auto value = coefficient(row);
        if (!pair_keys.emplace(a, b).second) throw std::runtime_error("Duplicate saved pedigree pair key");
        const bool known = a > 0 && b > 0 && nodes.contains(a) && nodes.contains(b);
        if (a <= 0 || b <= 0) ++nonpositive_pairs;
        pairs.push_back({{"cat_a_id_raw", std::to_string(a)}, {"cat_b_id_raw", std::to_string(b)},
            {"stored_coefficient_raw", value}, {"both_nodes_present", known}});
    }
    std::set<std::int64_t> membership_keys;
    for (const auto offset : membership_table.rows) {
        BinaryReader row(blob, offset);
        const auto id = row.read<std::int64_t>();
        if (!membership_keys.insert(id).second) throw std::runtime_error("Duplicate saved pedigree membership key");
        membership.push_back(std::to_string(id));
    }
    std::sort(pairs.begin(), pairs.end(), [](const json& a, const json& b) {
        return std::pair{a.at("cat_a_id_raw").get<std::string>(), a.at("cat_b_id_raw").get<std::string>()} <
            std::pair{b.at("cat_a_id_raw").get<std::string>(), b.at("cat_b_id_raw").get<std::string>()};
    });
    std::sort(membership.begin(), membership.end());
    json missing = json::array();
    for (const auto id : unresolved) missing.push_back(std::to_string(id));
    return {{"nodes", pedigree}, {"pair_coefficients_raw", pairs}, {"membership_ids_raw", membership},
        {"metadata", {{"available", true}, {"source", "files.pedigree"}, {"kind", "saved_records_only"},
            {"table_marker", "0xfffffffffffffff5"}, {"coefficient_semantics_verified", false},
            {"membership_semantics_verified", false}, {"node_count", pedigree.size()},
            {"pair_count", pairs.size()}, {"nonpositive_pair_id_count", nonpositive_pairs},
            {"unresolved_parent_ids", missing},
            {"table_capacities", {nodes_table.capacity, pairs_table.capacity, membership_table.capacity}},
            {"table_trailers_raw", {std::to_string(nodes_table.trailer), std::to_string(pairs_table.trailer),
                std::to_string(membership_table.trailer)}}}}};
}
}
