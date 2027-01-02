#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <map>
#include <nlohmann/json.hpp>

namespace autohouse {
struct RuleSet;
// Only call on the game's ready tick, after executable and MewUI validation.
bool verify_live_layout(std::uintptr_t game_base);
std::map<std::string,std::string> read_placed_pickups(std::uintptr_t base, std::uintptr_t house,
    const std::string& save_id, std::int64_t day);
// Small change detector only. Never authorizes an action or replaces a full observation.
std::vector<std::uint64_t> house_activity(std::uintptr_t base,std::uintptr_t house,bool placement);
nlohmann::json read_live_house_cats(std::uintptr_t game_base, std::uintptr_t house);
// Short-lived projection for a reviewed individual transfer. Never publish as a full snapshot.
nlohmann::json observe_transfer(std::uintptr_t base,std::uintptr_t house,const nlohmann::json& published,
    const std::string& target_id,bool readback);
enum class CardAction { Open, VerifySelected };
void house_card(std::uintptr_t base,std::uintptr_t house,
    const nlohmann::json& candidate,std::int64_t day,bool boxed,CardAction action);
nlohmann::json expedition_geometry(std::uintptr_t base,std::uintptr_t house,bool inspect_box=false);
void transfer_pool_member(std::uintptr_t base,std::uintptr_t house,const nlohmann::json& member,bool returning,
    const std::function<void()>& before_write,bool box_transfer=false);
nlohmann::json read_save_on_quit_observation(std::uintptr_t game_base);
// Ready game thread only. Uses the game's guarded PauseMenu save request.
// Caller must wait for deferred native removals before requesting persistence.
nlohmann::json request_native_house_save(std::uintptr_t game_base);
bool verify_test_food_layout(std::uintptr_t base);
void refill_test_food(std::uintptr_t base,std::uintptr_t house,std::int64_t day,int before,int target_food);
bool verify_management_layout(std::uintptr_t game_base);
bool verify_birth_observation_layout(std::uintptr_t game_base);
std::string read_active_save_id(std::uintptr_t game_base);
nlohmann::json read_quota_sample(std::uintptr_t base,std::uintptr_t list,bool uncapped,
    const std::map<std::uintptr_t,nlohmann::json>& inputs);
// The buffer is a vector of pointers to native candidate rows, not CatData*.
std::vector<std::string> read_birth_candidate_ids(std::uintptr_t begin, std::uintptr_t end);
nlohmann::json read_birth_candidate_sample(std::uintptr_t game_base, std::uintptr_t begin,
    std::uintptr_t end, const std::vector<std::string>& shuffled_ids,
    const std::map<std::uintptr_t,nlohmann::json>* generation_inputs = nullptr);
// Verified AD400/DD470 call only. Reads the actual function inputs before the
// native generation call; this is genetic evidence, not a complete House snapshot.
nlohmann::json read_birth_generation_inputs(std::uintptr_t game_base,std::uintptr_t parent_a,
    std::uintptr_t parent_b,double native_coi,std::uintptr_t effects);
// D8820/C7BE0 observation only: bounded native std::vector<string> reads.
nlohmann::json read_birth_skill_vector(std::uintptr_t vector);
nlohmann::json read_birth_active_slots(std::uintptr_t cat_data);
std::vector<std::string> read_birth_passive_ids(std::uintptr_t cat_data);
std::string read_birth_skill_id(std::uintptr_t native_string);
nlohmann::json apply_birth_target_mutations(std::uintptr_t base, std::uintptr_t child,
    std::uintptr_t parent_a, std::uintptr_t parent_b, const RuleSet& rules);
// Caller must run on the ready game thread; resolves stable IDs anew per call.
void apply_furniture_action(std::uintptr_t base,std::uintptr_t house,const nlohmann::json& current,const nlohmann::json& action);
void apply_live_house_action(std::uintptr_t game_base, std::uintptr_t house, const nlohmann::json& action);
}
