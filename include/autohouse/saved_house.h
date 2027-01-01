#pragma once
#include <cstdint>
#include <filesystem>
#include <span>
#include <nlohmann/json.hpp>

namespace autohouse {
// Save format 19 / house_state format 0. This is saved state, not live memory.
nlohmann::json decode_saved_cat(std::int64_t key, std::span<const std::uint8_t> blob, std::int64_t day);
nlohmann::json decode_house_positions(std::span<const std::uint8_t> blob);
nlohmann::json decode_furniture(std::int64_t key, std::span<const std::uint8_t> blob);
nlohmann::json decode_saved_pedigree(std::span<const std::uint8_t> blob);
nlohmann::json export_saved_house(const std::filesystem::path& save_file);
}
