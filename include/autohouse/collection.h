#pragma once
#include <filesystem>
#include <nlohmann/json.hpp>

namespace autohouse {
// Called only by the game thread on a fresh House capture.
void observe_collection(nlohmann::json& house, const std::filesystem::path& root,
    const std::filesystem::path& mailbox, std::uint64_t uptime);
}
