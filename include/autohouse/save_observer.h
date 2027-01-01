#pragma once
#include <filesystem>
#include <string>
#include "mewjector.h"

namespace autohouse {
// Opt-in call tracing only: never requests a save or changes its guards.
bool start_save_observer(const MewjectorAPI& loader, const std::filesystem::path& directory,
    const std::filesystem::path& log_directory, const std::string& session_id);
}
