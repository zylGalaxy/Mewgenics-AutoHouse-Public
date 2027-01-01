#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <nlohmann/json.hpp>
#include "runtime_target.h"

namespace autohouse {
inline constexpr auto baseline_sha256 = target::sha256;
inline constexpr auto baseline_steam_build = target::build;

std::string path_utf8(const std::filesystem::path& path);
std::filesystem::path current_executable();
std::string file_sha256(const std::filesystem::path& path);
bool matches_baseline(std::string_view sha256);
nlohmann::json probe_executable(const std::filesystem::path& executable);
void write_json(const std::filesystem::path& output, const nlohmann::json& report);
}
