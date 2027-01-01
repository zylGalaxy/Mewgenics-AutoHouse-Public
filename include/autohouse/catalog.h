#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <nlohmann/json.hpp>

namespace autohouse {
class Catalog {
public:
    explicit Catalog(nlohmann::json data);
    static Catalog load(const std::filesystem::path& path);
    const nlohmann::json* find(std::string_view category, std::string_view id) const;
    nlohmann::json describe(std::string_view category, std::string_view id, unsigned tier = 0) const;
    const nlohmann::json& data() const { return data_; }
private:
    nlohmann::json data_;
};
// Adds a separate static annotation; never fills unknown live/effective fields.
void annotate_saved_house(nlohmann::json& snapshot, const Catalog& catalog);
void annotate_live_house(nlohmann::json& snapshot, const Catalog& catalog);
}
