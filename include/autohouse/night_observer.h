#pragma once
#include <filesystem>
#include <string>
#include "mewjector.h"
#include "autohouse/domain.h"

namespace autohouse {
// Observation and save-scoped enhancements share a single generation hook.
bool start_night_observer(const MewjectorAPI& loader, const std::filesystem::path& mod_directory,
    const std::filesystem::path& log_directory, const std::string& session_id,
    const std::string& enhancement_save, const RuleSet& enhancements);
}
