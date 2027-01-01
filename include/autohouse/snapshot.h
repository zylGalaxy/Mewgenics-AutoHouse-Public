#pragma once
#include <filesystem>
#include <nlohmann/json.hpp>

namespace autohouse {
// Offline import: keeps partial/unavailable fields explicit and never marks an
// archived observation as current game state.
nlohmann::json load_house_snapshot(const std::filesystem::path& path);
nlohmann::json summarize_house_snapshot(const nlohmann::json& snapshot);
nlohmann::json missing_live_house_fields(const nlohmann::json& snapshot);
}
