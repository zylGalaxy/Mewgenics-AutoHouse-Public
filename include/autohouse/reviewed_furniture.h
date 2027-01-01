#pragma once
#include <nlohmann/json.hpp>
#include <set>
#include <string>

namespace autohouse {
nlohmann::json review_furniture_step(const nlohmann::json& before,const nlohmann::json& action,
    const std::set<std::string>& allowed_rooms);
void verify_furniture_step(const nlohmann::json& expected,const nlohmann::json& after);
}
