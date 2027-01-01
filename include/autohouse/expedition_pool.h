#pragma once
#include <nlohmann/json.hpp>
namespace autohouse {
nlohmann::json observe_box_membership(const nlohmann::json& slots,const nlohmann::json& members,
    const nlohmann::json& owners,bool gate);
// Bind a Studio request to the internally calculated preview. No caller-supplied moves.
nlohmann::json review_pool_request(const nlohmann::json& status,const nlohmann::json& request,
    std::uint64_t now);
nlohmann::json begin_expedition_pool(const nlohmann::json& snapshot,const nlohmann::json& report);
nlohmann::json inspect_expedition_pool(const nlohmann::json& snapshot,const nlohmann::json& journal);
// At most one transfer per tick. Persist the updated journal before calling native code.
nlohmann::json next_expedition_step(const nlohmann::json& actual,nlohmann::json& journal,bool returning,std::string& awaiting);
void bind_box_batch(nlohmann::json& journal,const nlohmann::json& snapshot);
nlohmann::json next_box_step(const nlohmann::json& actual,nlohmann::json& journal,bool recall,std::string& awaiting);
void locate_expedition_pool(nlohmann::json& journal,const nlohmann::json& geometry);
}
